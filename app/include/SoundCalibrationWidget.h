#pragma once

#include "harmonious/dsp/DspConfig.h"
#include "harmonious/library/LibraryDatabase.h"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QStackedWidget>
#include <QWidget>

#include <array>

class QNetworkAccessManager;

namespace harmonious::ui {

class EqCurveWidget;
class IconButton;
class SegmentedSwitchWidget;

// SoundID-style personalized listening calibration wizard (6 psychoacoustic stages, loudness-matched A/B/Neutral).
class SoundCalibrationWidget : public QWidget {
    Q_OBJECT
public:
    struct StageSpec {
        const char* title;
        const char* prompt;
        FilterType type;
        double freqHz;
        double q;
    };

    explicit SoundCalibrationWidget(LibraryDatabase* db, QWidget* parent = nullptr);

    void setBaselineConfig(const DspConfig& cfg);
    void refreshLibraryTracks();

signals:
    void previewDspRequested(const harmonious::DspConfig& cfg);
    void previewAudioRequested(const QString& localAudioPath);
    void restoreDspRequested();
    void profileSavedAndApplied(const QString& name, const harmonious::DspConfig& cfg);

private:
    void startCalibration();
    void loadCurrentComparison();
    void applyTestChoice(int choice); // 0=A, 1=Neutral, 2=B
    void finalizeProfile();
    void cancelCalibration();
    void downloadOpenReferenceSample();
    QString ensureOfflineReferenceWav() const;
    ParametricEqConfig buildCandidateEq(int activeStage, double deltaDb) const;
    double computeLoudnessOffsetDb(const ParametricEqConfig& eq) const;

    LibraryDatabase* db_ = nullptr;
    QNetworkAccessManager* nam_ = nullptr;
    DspConfig savedBaseline_;
    ParametricEqConfig baseEq_;
    ParametricEqConfig resultEq_;

    QStackedWidget* stack_ = nullptr;

    // Step 0: Setup
    QComboBox* sourceCombo_ = nullptr;
    QComboBox* trackCombo_ = nullptr;
    QComboBox* headphoneCombo_ = nullptr;
    QLabel* downloadStatus_ = nullptr;
    QString downloadedSamplePath_;

    // Step 1: Blind A/B Test
    QProgressBar* progress_ = nullptr;
    QLabel* stageTitle_ = nullptr;
    QLabel* stagePrompt_ = nullptr;
    QLabel* roundLabel_ = nullptr;
    IconButton* optABtn_ = nullptr;
    IconButton* optNBtn_ = nullptr;
    IconButton* optBBtn_ = nullptr;
    int stageIdx_ = 0;
    int subRound_ = 0; // 0=coarse (+-4.0 dB), 1=fine (+-1.8 dB)
    int listeningChoice_ = 1; // 0=A, 1=Neutral, 2=B
    bool flippedPolarity_ = false;
    std::array<double, 6> bandAccumDb_{};
    double curDeltaDb_ = 4.0;

    // Step 2: Result Preview
    EqCurveWidget* previewCurve_ = nullptr;
    SegmentedSwitchWidget* abPreviewSeg_ = nullptr;
    QLabel* summaryLabel_ = nullptr;
    QLineEdit* profileNameEdit_ = nullptr;
    bool activeTest_ = false;
};

} // namespace harmonious::ui
