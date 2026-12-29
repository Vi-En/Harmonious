#pragma once

#include "harmonious/dsp/DspConfig.h"
#include "harmonious/library/LibraryDatabase.h"
#include "harmonious/output/AudioOutput.h"

#include <QComboBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QWidget>

namespace harmonious::ui {

class ModuleManager;
class RotaryKnobWidget;
class SegmentedSwitchWidget;
class TactileToggleWidget;

class OutputSettingsWidget : public QWidget {
    Q_OBJECT
public:
    explicit OutputSettingsWidget(LibraryDatabase* db, ModuleManager* modules, QWidget* parent = nullptr);

    void setOutputSelection(const QString& backend, const QString& deviceId, uint32_t bufferMs);
    void setCrossfadeSec(double sec);
    void setSkipSilence(const SkipSilenceConfig& cfg);
    void setThemeMode(int mode);
    void setModulesRepo(const QString& repo);
    void setStemCacheLimitGb(int gb);
    void setUseDiscreteGpu(bool on);
    void setCloseToTray(bool on);
    void setAutoMixSettings(bool enabled, int style, double durationSec, bool useStems);
    void setDevicePresetBindings(const QMap<QString, QString>& bindings);
    void refreshPresetBindingsUi();
    void refreshDevices();
    void refreshFolders();
    void refreshModulesUi();
    void refreshStemCacheUi();
    void setScanStatus(const QString& status);

signals:
    void outputConfigChanged(const QString& backend, const QString& deviceId, uint32_t bufferMs);
    void crossfadeChanged(double sec);
    void skipSilenceChanged(const harmonious::SkipSilenceConfig& cfg);
    void themeModeChanged(int mode);
    void modulesRepoChanged(const QString& repo);
    void stemCacheLimitChanged(int gb);
    void discreteGpuChanged(bool on);
    void closeToTrayChanged(bool on);
    void autoMixSettingsChanged(bool enabled, int style, double durationSec, bool useStems);
    void devicePresetBindingChanged(const QString& deviceId, const QString& presetName);
    void rescanLibraryRequested();
    void scanLoudnessRequested();
    void scanAlbumLoudnessRequested();
    void addFolderRequested(const QString& folder);

private:
    void populateDevicesForBackend(const QString& backend);

    LibraryDatabase* db_ = nullptr;
    ModuleManager* modules_ = nullptr;
    std::vector<AudioDeviceInfo> allDevices_;
    QString desiredDevice_ = "default";
    bool updating_ = false;

    QComboBox* backendCombo_ = nullptr;
    QListWidget* deviceList_ = nullptr;
    QSlider* bufferSlider_ = nullptr;
    QLabel* bufferLabel_ = nullptr;
    QSlider* xfadeSlider_ = nullptr;
    QLabel* xfadeLabel_ = nullptr;
    TactileToggleWidget* skipSilTog_ = nullptr;
    RotaryKnobWidget* skipThreshKnob_ = nullptr;
    RotaryKnobWidget* skipDurKnob_ = nullptr;
    SegmentedSwitchWidget* themeSeg_ = nullptr;
    QLabel* dacCardTitle_ = nullptr;
    QLabel* dacCardDetail_ = nullptr;
    QWidget* dacCard_ = nullptr;
    QString detectedExclusiveDacId_;
    QLabel* devCapsLabel_ = nullptr;
    QComboBox* devPresetCombo_ = nullptr;
    QMap<QString, QString> devicePresetMap_;
    QListWidget* folderList_ = nullptr;
    QLabel* scanStatusLabel_ = nullptr;
    QWidget* modulesContainer_ = nullptr;
    QLabel* modulesStatusLabel_ = nullptr;
    QWidget* modProgressRow_ = nullptr;
    QProgressBar* modProgressBar_ = nullptr;
    QLabel* modProgressLabel_ = nullptr;
    QString activeModDownloadId_;
    QElapsedTimer modDownloadClock_;
    QWidget* repoEditWidget_ = nullptr;
    QLabel* stemCacheLabel_ = nullptr;
    QWidget* stemLimitSpinWidget_ = nullptr;
    TactileToggleWidget* gpuToggle_ = nullptr;
    QLabel* gpuStatusLabel_ = nullptr;
    TactileToggleWidget* closeToTrayTog_ = nullptr;
    TactileToggleWidget* autoMixTog_ = nullptr;
    QComboBox* autoMixStyleCombo_ = nullptr;
    QComboBox* autoMixDurCombo_ = nullptr;
    TactileToggleWidget* autoMixStemsTog_ = nullptr;
    bool refreshingDevices_ = false;
};

} // namespace harmonious::ui
