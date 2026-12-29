#pragma once

#include "harmonious/core/MeterSnapshot.h"
#include "harmonious/dsp/DspConfig.h"
#include "harmonious/library/LibraryDatabase.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QWidget>

#include <array>

namespace harmonious::ui {

class AnimatedStackWidget;
class EqCurveWidget;
class IconButton;
class NumericScrubberWidget;
class RotaryKnobWidget;
class SegmentedSwitchWidget;
class SignalChainBarWidget;
class TactileToggleWidget;

class DspStudioWidget : public QWidget {
    Q_OBJECT
public:
    explicit DspStudioWidget(LibraryDatabase* db, QWidget* parent = nullptr);

    void setDspConfig(const DspConfig& cfg, uint32_t sampleRate = 48000);
    DspConfig dspConfig() const { return config_; }
    void setSpectrum(const std::array<float, kSpectrumBins>& binsDb);
    void setBitPerfectChecked(bool on);
    void setActivePage(int pageIndex);
    void refreshPresets();
    void undoEq();
    void redoEq();
    void resetEq();

signals:
    void dspConfigChanged(const harmonious::DspConfig& cfg);

private:
    void buildUi();
    void syncControlsFromConfig();
    void updateSignalChainState();
    void syncBandInspector();
    void rebuildBandChipRail();
    void refreshPresetCombo();
    void applyPresetAtIndex(int idx);
    void toggleStageByLed(int stageIndex);
    void pushEqUndo(const ParametricEqConfig& before);
    void updateUndoRedoButtons();
    void emitChanged();

    LibraryDatabase* db_ = nullptr;
    DspConfig config_;
    uint32_t sampleRate_ = 48000;
    int selectedBand_ = 0;
    bool updating_ = false;

    // Unified 52px header
    IconButton* bitPerfectBtn_ = nullptr;
    SignalChainBarWidget* chainBar_ = nullptr;
    QComboBox* presetCombo_ = nullptr;
    AnimatedStackWidget* pageStack_ = nullptr;

    // Page 0: EQ & FRC (FabFilter-style Band Inspector + Chip Rail)
    IconButton* eqUndoBtn_ = nullptr;
    IconButton* eqRedoBtn_ = nullptr;
    std::vector<ParametricEqConfig> eqUndoStack_;
    std::vector<ParametricEqConfig> eqRedoStack_;
    TactileToggleWidget* eqEnableTog_ = nullptr;
    SegmentedSwitchWidget* eqModeSeg_ = nullptr;
    RotaryKnobWidget* eqPreampKnob_ = nullptr;
    AnimatedStackWidget* eqBodyStack_ = nullptr;
    EqCurveWidget* eqCurve_ = nullptr;

    QLabel* bandTitleLbl_ = nullptr;
    TactileToggleWidget* bandOnTog_ = nullptr;
    SegmentedSwitchWidget* bandChSeg_ = nullptr;
    QComboBox* bandTypeCombo_ = nullptr;
    NumericScrubberWidget* bandFreqScrub_ = nullptr;
    NumericScrubberWidget* bandGainScrub_ = nullptr;
    NumericScrubberWidget* bandQScrub_ = nullptr;
    IconButton* bandDelBtn_ = nullptr;
    QScrollArea* chipScroll_ = nullptr;
    QWidget* chipHost_ = nullptr;
    QHBoxLayout* chipLay_ = nullptr;

    std::array<QSlider*, kGraphicEqBands> geqSliders_{};
    std::array<QLabel*, kGraphicEqBands> geqLabels_{};

    // Page 1: FIR Convolution
    TactileToggleWidget* convEnableTog_ = nullptr;
    QLabel* convPathLabel_ = nullptr;
    RotaryKnobWidget* convWetKnob_ = nullptr;
    RotaryKnobWidget* convPreampKnob_ = nullptr;
    TactileToggleWidget* convNormTog_ = nullptr;

    // Page 2: Spatial & Alignment
    TactileToggleWidget* ambiEnableTog_ = nullptr;
    RotaryKnobWidget* ambiAttenKnob_ = nullptr;
    RotaryKnobWidget* ambiDelayKnob_ = nullptr;
    RotaryKnobWidget* ambiLpfKnob_ = nullptr;

    TactileToggleWidget* cfEnableTog_ = nullptr;
    SegmentedSwitchWidget* cfPresetSeg_ = nullptr;
    RotaryKnobWidget* cfCutoffKnob_ = nullptr;
    RotaryKnobWidget* cfFeedKnob_ = nullptr;

    TactileToggleWidget* delayEnableTog_ = nullptr;
    RotaryKnobWidget* delayLKnob_ = nullptr;
    RotaryKnobWidget* delayRKnob_ = nullptr;
    QLabel* delayDistLabel_ = nullptr;
    RotaryKnobWidget* masterPreampKnob_ = nullptr;
    RotaryKnobWidget* balanceKnob_ = nullptr;
    TactileToggleWidget* monoTog_ = nullptr;
    TactileToggleWidget* swapTog_ = nullptr;
    TactileToggleWidget* invLTog_ = nullptr;
    TactileToggleWidget* invRTog_ = nullptr;

    // Page 3: Dynamics & Loudness
    TactileToggleWidget* alEnableTog_ = nullptr;
    RotaryKnobWidget* alStrengthKnob_ = nullptr;

    SegmentedSwitchWidget* rgModeSeg_ = nullptr;
    RotaryKnobWidget* rgWithKnob_ = nullptr;
    RotaryKnobWidget* rgWithoutKnob_ = nullptr;
    TactileToggleWidget* rgClipTog_ = nullptr;

    TactileToggleWidget* agcEnableTog_ = nullptr;
    RotaryKnobWidget* agcTargetKnob_ = nullptr;
    RotaryKnobWidget* agcBoostKnob_ = nullptr;
    RotaryKnobWidget* agcGateKnob_ = nullptr;

    TactileToggleWidget* compEnableTog_ = nullptr;
    RotaryKnobWidget* compThreshKnob_ = nullptr;
    RotaryKnobWidget* compRatioKnob_ = nullptr;
    RotaryKnobWidget* compAttackKnob_ = nullptr;
    RotaryKnobWidget* compReleaseKnob_ = nullptr;
    RotaryKnobWidget* compMakeupKnob_ = nullptr;

    TactileToggleWidget* limEnableTog_ = nullptr;
    RotaryKnobWidget* limCeilKnob_ = nullptr;
    RotaryKnobWidget* limLookKnob_ = nullptr;
    TactileToggleWidget* limSoftClipTog_ = nullptr;

    // Page 4: Rate, DSD, Pitch & Dither
    QComboBox* rsModeCombo_ = nullptr;
    QComboBox* rsRateCombo_ = nullptr;
    SegmentedSwitchWidget* rsQualSeg_ = nullptr;
    SegmentedSwitchWidget* rsPhaseSeg_ = nullptr;
    RotaryKnobWidget* rsPassbandKnob_ = nullptr;

    SegmentedSwitchWidget* dsdModeSeg_ = nullptr;
    RotaryKnobWidget* dsdGainKnob_ = nullptr;

    TactileToggleWidget* tpEnableTog_ = nullptr;
    RotaryKnobWidget* tpTempoKnob_ = nullptr;
    RotaryKnobWidget* tpPitchKnob_ = nullptr;
    TactileToggleWidget* tpFormantTog_ = nullptr;
    TactileToggleWidget* tpR3Tog_ = nullptr;

    QComboBox* ditherModeCombo_ = nullptr;
    SegmentedSwitchWidget* ditherBitsSeg_ = nullptr;
    TactileToggleWidget* subsonicTog_ = nullptr;
    RotaryKnobWidget* subsonicKnob_ = nullptr;
    TactileToggleWidget* ultrasonicTog_ = nullptr;
    RotaryKnobWidget* ultrasonicKnob_ = nullptr;
};

} // namespace harmonious::ui
