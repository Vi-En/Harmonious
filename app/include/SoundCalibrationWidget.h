#pragma once

#include "harmonious/dsp/CalibrationMath.h"
#include "harmonious/dsp/DspConfig.h"
#include "harmonious/library/LibraryDatabase.h"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
#include <QTableWidget>
#include <QWidget>

#include <array>
#include <vector>

class QNetworkAccessManager;

namespace harmonious::ui {

class BandFocusStripWidget;
class EqCurveWidget;
class IconButton;
class SegmentedSwitchWidget;

// Analytical SoundID-style personalized calibration wizard:
// - Studio Analytical (8-band ISO, 3-step staircase) or Quick (6-band, 2-step)
// - Exact ITU-R BS.1770 K-weighted loudness matching (prevents louder = better bias)
// - 5 reference target curves + AutoEQ headphone baseline + L/R balance trim
// - 24-bit/48 kHz lossless offline reference music & -18 dBFS pink noise signals
// - Results dashboard with 3-way preview, 0-150% strength scaler, telemetry strip,
//   per-band breakdown table, consistency score, and Equalizer APO export.
class SoundCalibrationWidget : public QWidget {
    Q_OBJECT
public:
    struct StageSpec {
        const char* title;
        const char* prompt;
        FilterType type;
        double freqHz;
        double lowHz;
        double highHz;
        double q;
    };

    explicit SoundCalibrationWidget(LibraryDatabase* db, QWidget* parent = nullptr);

    void setBaselineConfig(const DspConfig& cfg);
    void refreshLibraryTracks();

    // Deterministic preview states for automated visual smoke audits.
    void showSmokeActiveTest();
    void showSmokeResults();
    void resetToSetup();

signals:
    void previewDspRequested(const harmonious::DspConfig& cfg);
    void previewAudioRequested(const QString& localAudioPath);
    void restoreDspRequested();
    void profileSavedAndApplied(const QString& name, const harmonious::DspConfig& cfg);

private:
    void buildSetupPage();
    void buildTestPage();
    void buildResultsPage();

    void startCalibration();
    void loadCurrentComparison();
    void selectChoice(int choice); // 0=A, 1=Neutral, 2=B
    void applyTestChoice(int choice);
    void stepBackStage();
    void finalizeProfile();
    void rebuildScaledResult(bool emitPreview);
    void cancelCalibration();
    void toggleCenterBalanceTest(bool on);
    void downloadOpenReferenceSample();

    QString ensureOfflineMusicWav() const;
    QString ensureOfflinePinkNoiseWav() const;
    ParametricEqConfig buildTargetBaselineEq() const;
    ParametricEqConfig buildCandidateEq(int activeStage, double trialTotalDb, double* outKCompDb = nullptr) const;
    double computeConsistencyPercent() const;
    double balanceDbToLinear(double db) const;

    LibraryDatabase* db_ = nullptr;
    QNetworkAccessManager* nam_ = nullptr;
    DspConfig savedBaseline_;
    ParametricEqConfig baseEq_;       // Headphone AutoEQ baseline only
    ParametricEqConfig targetBaseEq_; // Headphone AutoEQ + Reference Target Curve
    ParametricEqConfig resultEq_;     // Scaled composite (targetBaseEq_ + scaled personal deltas)

    std::vector<StageSpec> activeStages_;
    std::vector<double> bandAccumDb_;
    std::vector<std::array<int, 3>> stageRoundDir_; // -1/0/+1 polarity-corrected direction per round

    QStackedWidget* stack_ = nullptr;

    // Step 0: Setup
    QComboBox* sourceCombo_ = nullptr;
    QComboBox* trackCombo_ = nullptr;
    SegmentedSwitchWidget* modeSeg_ = nullptr;
    QComboBox* targetCombo_ = nullptr;
    QLabel* targetDescLabel_ = nullptr;
    QComboBox* headphoneCombo_ = nullptr;
    QSlider* balanceSlider_ = nullptr;
    QLabel* balanceValueLabel_ = nullptr;
    QPushButton* centerTestBtn_ = nullptr;
    QLabel* downloadStatus_ = nullptr;
    QString downloadedSamplePath_;
    double balanceTrimDb_ = 0.0;
    bool centerTesting_ = false;
    bool studioMode_ = true; // true = 8-band 3-step, false = 6-band 2-step

    // Step 1: Blind A/B Test
    QProgressBar* progress_ = nullptr;
    QLabel* roundLabel_ = nullptr;
    QLabel* kMatchLabel_ = nullptr;
    QLabel* switchCountLabel_ = nullptr;
    QPushButton* backBtn_ = nullptr;
    BandFocusStripWidget* focusStrip_ = nullptr;
    QLabel* stageTitle_ = nullptr;
    QLabel* stagePrompt_ = nullptr;
    IconButton* optABtn_ = nullptr;
    IconButton* optNBtn_ = nullptr;
    IconButton* optBBtn_ = nullptr;
    int stageIdx_ = 0;
    int subRound_ = 0;
    int switchCount_ = 0;
    int listeningChoice_ = 1; // 0=A, 1=Neutral, 2=B
    bool flippedPolarity_ = false;
    double curDeltaDb_ = 3.5;

    // Step 2: Analytical Results Dashboard
    EqCurveWidget* previewCurve_ = nullptr;
    SegmentedSwitchWidget* abPreviewSeg_ = nullptr;
    QSlider* strengthSlider_ = nullptr;
    QLabel* strengthLabel_ = nullptr;
    QLabel* metricPeakBoost_ = nullptr;
    QLabel* metricMaxCut_ = nullptr;
    QLabel* metricPreamp_ = nullptr;
    QLabel* metricTilt_ = nullptr;
    QLabel* metricBalance_ = nullptr;
    QLabel* metricConsistency_ = nullptr;
    QTableWidget* bandTable_ = nullptr;
    QLineEdit* profileNameEdit_ = nullptr;
    QLabel* exportStatusLabel_ = nullptr;
    double strengthScale_ = 1.0;
    bool activeTest_ = false;
};

} // namespace harmonious::ui
