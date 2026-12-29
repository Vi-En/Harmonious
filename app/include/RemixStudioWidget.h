#pragma once

#include "harmonious/library/LibraryDatabase.h"
#include "harmonious/remix/RemixEngine.h"

#include <QComboBox>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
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
class SegmentedSwitchWidget;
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
    void setModeIndex(int mode); // 0=Quick Mashup, 1=4-Stem Studio
    void loadQuickMashupTrack(const QString& segmentKey, bool asVocals = true);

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
    QWidget* buildQuickMashupPage();
    void syncUiFromConfig();
    void syncQuickMashupUi();
    void populateQuickMashupList(int deck);
    void requestDeckArtworkAsync(const QString& path);
    void updateDeckHeroArt(int deck, const QString& path);
    void updateGpuHint();
    void pushLiveParams();
    void applyMashupGains();
    void refreshMashupMatches();
    void scanLibraryBpmKey();
    void mixAndPlayQuickMashup();
    void swapMashupDecks();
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
    SegmentedSwitchWidget* modeSwitch_ = nullptr;
    QStackedWidget* modeStack_ = nullptr;
    // Quick Mashup (Page 0) controls
    QLabel* qmVocArt_ = nullptr;
    QLabel* qmInstArt_ = nullptr;
    QLabel* qmVocTitle_ = nullptr;
    QLabel* qmInstTitle_ = nullptr;
    QLabel* qmVocStatus_ = nullptr;
    QLabel* qmInstStatus_ = nullptr;
    QLabel* qmVocMeta_ = nullptr;
    QLabel* qmInstMeta_ = nullptr;
    QLineEdit* qmVocSearch_ = nullptr;
    QLineEdit* qmInstSearch_ = nullptr;
    QListWidget* qmVocList_ = nullptr;
    QListWidget* qmInstList_ = nullptr;
    QSlider* qmVocGain_ = nullptr;
    QSlider* qmInstGain_ = nullptr;
    NumericScrubberWidget* qmVocSpeed_ = nullptr;
    NumericScrubberWidget* qmInstSpeed_ = nullptr;
    NumericScrubberWidget* qmVocPitch_ = nullptr;
    NumericScrubberWidget* qmInstPitch_ = nullptr;
    QSlider* qmBlendSlider_ = nullptr;
    QProgressBar* qmVocMeter_ = nullptr;
    QProgressBar* qmInstMeter_ = nullptr;
    QProgressBar* qmProgBar_ = nullptr;
    QPushButton* qmDrumsBtn_ = nullptr;
    QPushButton* qmBassBtn_ = nullptr;
    QPushButton* qmOtherBtn_ = nullptr;
    QPushButton* qmMixBtn_ = nullptr;
    QPushButton* qmCancelBtn_ = nullptr;
    QPushButton* qmScanLibBtn_ = nullptr;
    TactileToggleWidget* qmSyncToggle_ = nullptr;
    NumericScrubberWidget* qmBpmScrub_ = nullptr;
    QComboBox* qmKeyMatchCombo_ = nullptr;
    QLabel* qmGpuHint_ = nullptr;
    QListWidget* qmMatchesList_ = nullptr;
    QHash<QString, QPixmap> artCache_;
    std::atomic<uint64_t> artGen_{0};
    double qmVocGainDb_ = 0.0;
    double qmInstGainDb_ = 0.0;
    double qmBlend_ = 0.0; // -1.0 vocals .. 0 balanced .. +1.0 inst
    int qmKeyMatchMode_ = 2; // 0=Match Inst, 1=Match Vocals, 2=Original (default: preserve individual keys!)
    bool qmScanningLib_ = false;
    QString qmVocKey_;
    QString qmInstKey_;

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
