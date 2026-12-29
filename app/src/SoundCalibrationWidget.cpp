#include "SoundCalibrationWidget.h"
#include "EqCurveWidget.h"
#include "IconButton.h"
#include "SegmentedSwitchWidget.h"
#include "SettingsStore.h"
#include "Theme.h"
#include "harmonious/dsp/AutoEqParser.h"
#include "harmonious/dsp/ParametricEq.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace harmonious::ui {

namespace {
constexpr double kPi = 3.14159265358979323846;

constexpr std::array<SoundCalibrationWidget::StageSpec, 6> kStages = {{
    {"Sub-Bass Weight",   "Compare low-end depth and rumble. Pick the option that feels naturally grounded.", FilterType::LowShelf,  55.0,    0.70},
    {"Mid-Bass Punch",    "Focus on kick drums and bass attack. Pick the tighter, more balanced punch.",       FilterType::Peaking,  135.0,    1.10},
    {"Warmth & Body",     "Listen to lower vocals and guitars. Pick the sound with cleaner warmth.",          FilterType::Peaking,  320.0,    1.00},
    {"Vocal Presence",    "Focus on lead vocals and snare clarity. Pick what sounds most intimate.",          FilterType::Peaking, 1800.0,    1.20},
    {"Clarity & Detail",  "Listen to cymbals, consonants, and texture. Pick crispness without harshness.",    FilterType::Peaking, 5500.0,    1.30},
    {"Air & Extension",   "Focus on openness and room ambience above vocals. Pick the most natural air.",     FilterType::HighShelf, 12000.0, 0.70}
}};

// Generates a lossless 48 kHz 16-bit full-spectrum acoustic studio reference loop (zero external dependency!).
bool generateReferenceLoopWav(const QString& path) {
    constexpr uint32_t kRate = 48000;
    constexpr uint32_t kChannels = 2;
    constexpr uint32_t kSeconds = 12;
    constexpr uint32_t kFrames = kRate * kSeconds;

    std::vector<int16_t> pcm(kFrames * kChannels, 0);
    std::mt19937 rng(421337);
    std::uniform_real_distribution<double> uni(-1.0, 1.0);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

    // Warm Cmaj9 / Am9 chord progression freqs
    const double chords[4][4] = {
        {65.41, 164.81, 246.94, 293.66},
        {55.00, 164.81, 261.63, 329.63},
        {43.65, 174.61, 261.63, 329.63},
        {49.00, 196.00, 293.66, 392.00}
    };

    for (uint32_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const int ci = (i / (kRate * 3)) % 4;
        const double localT = std::fmod(t, 3.0);
        const double env = std::min(1.0, localT / 0.18) * std::min(1.0, (3.0 - localT) / 0.25);

        // Harmonic pad + sub bass
        double pad = 0.0;
        for (int n = 0; n < 4; ++n) {
            const double f = chords[ci][n];
            pad += (0.28 / (n + 1.0)) * (std::sin(2.0 * kPi * f * t) + 0.35 * std::sin(4.0 * kPi * f * t));
        }

        // Gentle rhythmic hi-hat & kick pulse for transient testing (120 BPM)
        const double beatT = std::fmod(t, 0.5);
        const double kick = std::exp(-beatT * 24.0) * std::sin(2.0 * kPi * (55.0 + 70.0 * std::exp(-beatT * 30.0)) * beatT);
        const double white = uni(rng);
        // Voss-like pink noise bed at subtle studio level to excite all EQ bands evenly
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double pink = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.025;
        b6 = white * 0.115926;

        const double hat = (std::fmod(t + 0.25, 0.5) < 0.06)
            ? white * std::exp(-std::fmod(t + 0.25, 0.5) * 70.0) * 0.09
            : 0.0;

        // Fade edges for seamless loop
        double loopFade = 1.0;
        if (t < 0.08) loopFade = t / 0.08;
        else if (t > kSeconds - 0.08) loopFade = (kSeconds - t) / 0.08;

        const double l = std::clamp((pad * env * 0.58 + kick * 0.26 + pink + hat * 0.8) * loopFade, -0.92, 0.92);
        const double r = std::clamp((pad * env * 0.56 + kick * 0.26 + pink * 0.98 + hat * 1.1) * loopFade, -0.92, 0.92);
        pcm[i * 2 + 0] = static_cast<int16_t>(std::llround(l * 32767.0));
        pcm[i * 2 + 1] = static_cast<int16_t>(std::llround(r * 32767.0));
    }

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;

    const uint32_t dataSize = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    const uint32_t riffSize = 36 + dataSize;
    const uint32_t byteRate = kRate * kChannels * 2;
    const uint16_t blockAlign = kChannels * 2;
    const uint16_t bits = 16;
    const uint16_t pcmFmt = 1;
    const uint32_t fmtSize = 16;

    f.write("RIFF", 4); f.write(reinterpret_cast<const char*>(&riffSize), 4);
    f.write("WAVEfmt ", 8); f.write(reinterpret_cast<const char*>(&fmtSize), 4);
    f.write(reinterpret_cast<const char*>(&pcmFmt), 2);
    f.write(reinterpret_cast<const char*>(&kChannels), 2);
    f.write(reinterpret_cast<const char*>(&kRate), 4);
    f.write(reinterpret_cast<const char*>(&byteRate), 4);
    f.write(reinterpret_cast<const char*>(&blockAlign), 2);
    f.write(reinterpret_cast<const char*>(&bits), 2);
    f.write("data", 4); f.write(reinterpret_cast<const char*>(&dataSize), 4);
    f.write(reinterpret_cast<const char*>(pcm.data()), dataSize);
    return true;
}
} // namespace

SoundCalibrationWidget::SoundCalibrationWidget(LibraryDatabase* db, QWidget* parent)
    : QWidget(parent), db_(db), nam_(new QNetworkAccessManager(this)) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Unified 52px header
    auto* hdr = new QWidget();
    hdr->setFixedHeight(52);
    auto* hLay = new QHBoxLayout(hdr);
    hLay->setContentsMargins(24, 0, 24, 0);
    auto* title = new QLabel("Sound Calibration");
    title->setObjectName("viewTitle");
    hLay->addWidget(title);
    hLay->addStretch();
    auto* sub = new QLabel("6-Stage Blind A/B Preference Test");
    sub->setObjectName("subtle");
    hLay->addWidget(sub);
    root->addWidget(hdr);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    root->addWidget(div);

    stack_ = new QStackedWidget();

    // === PAGE 0: Setup ===
    {
        auto* p0 = new QWidget();
        auto* lay = new QVBoxLayout(p0);
        lay->setContentsMargins(28, 24, 28, 24);
        lay->setSpacing(16);

        auto* intro = new QLabel("Build a personalized Parametric EQ tailored to your ears and headphones. "
                                 "Each stage loudness-matches Option A, Neutral, and Option B so volume never biases your choice.");
        intro->setObjectName("muted");
        intro->setWordWrap(true);
        intro->setMaximumWidth(680);
        lay->addWidget(intro);

        auto* card = new QFrame();
        card->setObjectName("rackModule");
        card->setMaximumWidth(720);
        auto* cLay = new QVBoxLayout(card);
        cLay->setContentsMargins(20, 18, 20, 18);
        cLay->setSpacing(14);

        auto* srcLbl = new QLabel("REFERENCE AUDIO");
        srcLbl->setObjectName("moduleTitle");
        cLay->addWidget(srcLbl);

        sourceCombo_ = new QComboBox();
        sourceCombo_->addItems({"Built-in Full-Spectrum Studio Reference (Offline)",
                                "Downloaded Open-Source CC0 Acoustic Sample",
                                "Track From My Local Library"});
        cLay->addWidget(sourceCombo_);

        trackCombo_ = new QComboBox();
        trackCombo_->setVisible(false);
        cLay->addWidget(trackCombo_);

        auto* dlRow = new QHBoxLayout();
        auto* dlBtn = new IconButton(IconId::Download, "Download CC0 Sample", IconButton::Style::Tonal);
        dlBtn->setFixedHeight(28);
        connect(dlBtn, &IconButton::clicked, this, &SoundCalibrationWidget::downloadOpenReferenceSample);
        downloadStatus_ = new QLabel("Built-in studio reference works instantly offline.");
        downloadStatus_->setObjectName("subtle");
        dlRow->addWidget(dlBtn);
        dlRow->addWidget(downloadStatus_, 1);
        cLay->addLayout(dlRow);

        connect(sourceCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
            trackCombo_->setVisible(idx == 2);
            if (idx == 2) refreshLibraryTracks();
        });

        auto* sep = new QFrame();
        sep->setObjectName("hairline");
        sep->setFixedHeight(1);
        cLay->addWidget(sep);

        auto* hpLbl = new QLabel("HEADPHONE BASELINE (OPTIONAL)");
        hpLbl->setObjectName("moduleTitle");
        cLay->addWidget(hpLbl);

        headphoneCombo_ = new QComboBox();
        for (const auto& p : AutoEqParser::builtinPresets()) {
            headphoneCombo_->addItem(QString::fromStdString(p.name));
        }
        cLay->addWidget(headphoneCombo_);
        lay->addWidget(card);

        auto* startRow = new QHBoxLayout();
        auto* startBtn = new QPushButton("Begin Listening Test");
        startBtn->setFixedHeight(36);
        startBtn->setMinimumWidth(180);
        connect(startBtn, &QPushButton::clicked, this, &SoundCalibrationWidget::startCalibration);
        startRow->addWidget(startBtn);
        startRow->addStretch();
        lay->addLayout(startRow);
        lay->addStretch();
        stack_->addWidget(p0);
    }

    // === PAGE 1: Blind A/B Listening Test ===
    {
        auto* p1 = new QWidget();
        auto* lay = new QVBoxLayout(p1);
        lay->setContentsMargins(28, 24, 28, 24);
        lay->setSpacing(18);

        auto* topRow = new QHBoxLayout();
        roundLabel_ = new QLabel("STAGE 1 OF 6");
        roundLabel_->setObjectName("sectionLabel");
        topRow->addWidget(roundLabel_);
        topRow->addStretch();
        auto* cancelBtn = new QPushButton("Cancel");
        connect(cancelBtn, &QPushButton::clicked, this, &SoundCalibrationWidget::cancelCalibration);
        topRow->addWidget(cancelBtn);
        lay->addLayout(topRow);

        progress_ = new QProgressBar();
        progress_->setRange(0, 12);
        progress_->setValue(0);
        progress_->setTextVisible(false);
        progress_->setFixedHeight(4);
        lay->addWidget(progress_);

        lay->addStretch(1);

        stageTitle_ = new QLabel("Sub-Bass Weight");
        stageTitle_->setFont(makeUiFont(22, QFont::DemiBold));
        stageTitle_->setAlignment(Qt::AlignCenter);
        lay->addWidget(stageTitle_);

        stagePrompt_ = new QLabel();
        stagePrompt_->setObjectName("muted");
        stagePrompt_->setAlignment(Qt::AlignCenter);
        stagePrompt_->setWordWrap(true);
        lay->addWidget(stagePrompt_);

        auto* cardsRow = new QHBoxLayout();
        cardsRow->setSpacing(16);
        cardsRow->addStretch();

        auto makeChoiceBtn = [this](const QString& label, int choiceIdx) {
            auto* b = new IconButton(IconId::Calibration, label, IconButton::Style::Tonal);
            b->setCheckable(true);
            b->setFixedSize(168, 72);
            b->setIconSizePx(16);
            connect(b, &IconButton::clicked, this, [this, choiceIdx]() {
                listeningChoice_ = choiceIdx;
                optABtn_->setChecked(choiceIdx == 0);
                optNBtn_->setChecked(choiceIdx == 1);
                optBBtn_->setChecked(choiceIdx == 2);
                loadCurrentComparison();
            });
            return b;
        };

        optABtn_ = makeChoiceBtn("Option A", 0);
        optNBtn_ = makeChoiceBtn("Neutral", 1);
        optBBtn_ = makeChoiceBtn("Option B", 2);
        optNBtn_->setChecked(true);
        cardsRow->addWidget(optABtn_);
        cardsRow->addWidget(optNBtn_);
        cardsRow->addWidget(optBBtn_);
        cardsRow->addStretch();
        lay->addLayout(cardsRow);

        auto* confirmRow = new QHBoxLayout();
        confirmRow->addStretch();
        auto* nextBtn = new QPushButton("Lock Preference && Next");
        nextBtn->setFixedHeight(36);
        nextBtn->setMinimumWidth(200);
        connect(nextBtn, &QPushButton::clicked, this, [this]() {
            applyTestChoice(listeningChoice_);
        });
        confirmRow->addWidget(nextBtn);
        confirmRow->addStretch();
        lay->addLayout(confirmRow);

        lay->addStretch(1);
        stack_->addWidget(p1);
    }

    // === PAGE 2: Result Preview & Save ===
    {
        auto* p2 = new QWidget();
        auto* lay = new QVBoxLayout(p2);
        lay->setContentsMargins(28, 20, 28, 20);
        lay->setSpacing(14);

        auto* topRow = new QHBoxLayout();
        auto* rTitle = new QLabel("Your Personal Sound Profile");
        rTitle->setFont(makeUiFont(18, QFont::DemiBold));
        topRow->addWidget(rTitle);
        topRow->addStretch();
        abPreviewSeg_ = new SegmentedSwitchWidget({"Original", "Personalized"});
        abPreviewSeg_->setCompact(true);
        abPreviewSeg_->setCurrentIndex(1, false);
        connect(abPreviewSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
            DspConfig cfg = savedBaseline_;
            cfg.bitPerfectMode = false;
            cfg.eq = (idx == 1) ? resultEq_ : baseEq_;
            emit previewDspRequested(cfg);
        });
        topRow->addWidget(abPreviewSeg_);
        lay->addLayout(topRow);

        previewCurve_ = new EqCurveWidget();
        previewCurve_->setMinimumHeight(240);
        lay->addWidget(previewCurve_, 1);

        summaryLabel_ = new QLabel();
        summaryLabel_->setObjectName("mono");
        summaryLabel_->setWordWrap(true);
        lay->addWidget(summaryLabel_);

        auto* saveRow = new QHBoxLayout();
        saveRow->setSpacing(10);
        profileNameEdit_ = new QLineEdit("Personal Calibration");
        profileNameEdit_->setFixedWidth(260);
        saveRow->addWidget(profileNameEdit_);
        auto* discardBtn = new QPushButton("Discard");
        connect(discardBtn, &QPushButton::clicked, this, &SoundCalibrationWidget::cancelCalibration);
        auto* applyBtn = new QPushButton("Apply && Save Preset");
        applyBtn->setFixedHeight(32);
        connect(applyBtn, &QPushButton::clicked, this, [this]() {
            const QString name = profileNameEdit_->text().trimmed().isEmpty()
                ? QStringLiteral("Personal Calibration")
                : profileNameEdit_->text().trimmed();
            DspConfig out = savedBaseline_;
            out.bitPerfectMode = false;
            out.eq = resultEq_;
            out.eq.enabled = true;
            out.eq.graphicMode = false;
            if (db_) {
                db_->saveDspPreset(name.toStdString(), SettingsStore::dspToJsonString(out).toStdString());
            }
            activeTest_ = false;
            stack_->setCurrentIndex(0);
            emit profileSavedAndApplied(name, out);
        });
        saveRow->addStretch();
        saveRow->addWidget(discardBtn);
        saveRow->addWidget(applyBtn);
        lay->addLayout(saveRow);
        stack_->addWidget(p2);
    }

    root->addWidget(stack_, 1);
}

void SoundCalibrationWidget::setBaselineConfig(const DspConfig& cfg) {
    if (!activeTest_) savedBaseline_ = cfg;
}

void SoundCalibrationWidget::refreshLibraryTracks() {
    if (!db_ || !trackCombo_) return;
    trackCombo_->clear();
    for (const auto& t : db_->allTracks()) {
        if (t.isCueTrack) continue;
        trackCombo_->addItem(QString::fromStdString(t.displayTitle() + " — " + t.displayArtist()),
                             QString::fromStdString(t.path));
    }
}

QString SoundCalibrationWidget::ensureOfflineReferenceWav() const {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/calibration-samples";
    QDir().mkpath(dir);
    const QString path = dir + "/studio_reference_loop.wav";
    if (!QFileInfo::exists(path)) {
        generateReferenceLoopWav(path);
    }
    return path;
}

void SoundCalibrationWidget::downloadOpenReferenceSample() {
    downloadStatus_->setText("Downloading open-source CC0 reference clip...");
    // Public-domain classical recording from Wikimedia Commons (offline studio WAV remains default)
    const QUrl url("https://upload.wikimedia.org/wikipedia/commons/e/eb/Beethoven_Moonlight_1st_movement.ogg");
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, "Harmonious/3.0 (Desktop Audio Calibration)");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);

    QNetworkReply* reply = nam_->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            downloadStatus_->setText("Download failed — using built-in offline studio reference.");
            return;
        }
        const QByteArray bytes = reply->readAll();
        if (bytes.size() < 4096) {
            downloadStatus_->setText("Sample invalid — using built-in offline studio reference.");
            return;
        }
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/calibration-samples";
        QDir().mkpath(dir);
        const QString path = dir + "/cc0_reference.ogg";
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(bytes);
            downloadedSamplePath_ = path;
            sourceCombo_->setCurrentIndex(1);
            downloadStatus_->setText("CC0 reference sample saved locally.");
        }
    });
}

ParametricEqConfig SoundCalibrationWidget::buildCandidateEq(int activeStage, double deltaDb) const {
    ParametricEqConfig eq = baseEq_;
    eq.enabled = true;
    eq.graphicMode = false;
    // Append previously locked stages
    for (int s = 0; s < activeStage && s < 6; ++s) {
        if (std::abs(bandAccumDb_[s]) > 0.15) {
            eq.bands.push_back({true, kStages[s].type, kStages[s].freqHz, bandAccumDb_[s], kStages[s].q, EqChannel::Stereo});
        }
    }
    if (activeStage < 6 && std::abs(deltaDb) > 0.05) {
        eq.bands.push_back({true, kStages[activeStage].type, kStages[activeStage].freqHz, deltaDb, kStages[activeStage].q, EqChannel::Stereo});
    }
    eq.preampDb += computeLoudnessOffsetDb(eq);
    return eq;
}

double SoundCalibrationWidget::computeLoudnessOffsetDb(const ParametricEqConfig& eq) const {
    // Approximate perceptual RMS loudness match across 10 log-spaced bands (prevents louder = better bias!)
    ParametricEq tmp;
    tmp.configure(eq, 48000, 2);
    const double freqs[10] = {55, 110, 220, 440, 880, 1760, 3520, 5500, 9000, 13000};
    double sumDb = 0.0;
    double maxBoost = 0.0;
    for (double f : freqs) {
        const double m = tmp.compositeMagnitudeDb(f, 48000.0);
        sumDb += m;
        if (m > maxBoost) maxBoost = m;
    }
    const double avgDb = sumDb / 10.0;
    return -std::max(avgDb * 0.65, maxBoost - 0.5 > 0 ? maxBoost * 0.5 : 0.0);
}

void SoundCalibrationWidget::startCalibration() {
    activeTest_ = true;
    stageIdx_ = 0;
    subRound_ = 0;
    bandAccumDb_.fill(0.0);

    // Pick baseline headphone preset
    baseEq_ = ParametricEqConfig{};
    const QString hpName = headphoneCombo_->currentText();
    for (const auto& p : AutoEqParser::builtinPresets()) {
        if (QString::fromStdString(p.name) == hpName) {
            baseEq_ = p.config;
            break;
        }
    }

    // Start playing reference audio
    QString refPath;
    if (sourceCombo_->currentIndex() == 1 && QFileInfo::exists(downloadedSamplePath_)) {
        refPath = downloadedSamplePath_;
    } else if (sourceCombo_->currentIndex() == 2 && trackCombo_->count() > 0) {
        refPath = trackCombo_->currentData().toString();
    } else {
        refPath = ensureOfflineReferenceWav();
    }
    emit previewAudioRequested(refPath);

    std::mt19937 rng{std::random_device{}()};
    flippedPolarity_ = (rng() % 2) == 0;
    listeningChoice_ = 1;
    optNBtn_->setChecked(true);
    optABtn_->setChecked(false);
    optBBtn_->setChecked(false);

    stack_->setCurrentIndex(1);
    loadCurrentComparison();
}

void SoundCalibrationWidget::loadCurrentComparison() {
    if (stageIdx_ >= 6) return;
    const auto& st = kStages[stageIdx_];
    const int stepNum = stageIdx_ * 2 + subRound_;
    progress_->setValue(stepNum);
    roundLabel_->setText(QString("STAGE %1 OF 6  ·  %2").arg(stageIdx_ + 1).arg(subRound_ == 0 ? "COARSE" : "REFINE"));
    stageTitle_->setText(QString::fromLatin1(st.title));
    stagePrompt_->setText(QString::fromLatin1(st.prompt));

    curDeltaDb_ = (subRound_ == 0) ? 4.0 : 1.8;
    double trialDb = 0.0;
    if (listeningChoice_ == 0) trialDb = flippedPolarity_ ? -curDeltaDb_ : curDeltaDb_;
    else if (listeningChoice_ == 2) trialDb = flippedPolarity_ ? curDeltaDb_ : -curDeltaDb_;

    DspConfig cfg = savedBaseline_;
    cfg.bitPerfectMode = false;
    cfg.eq = buildCandidateEq(stageIdx_, bandAccumDb_[stageIdx_] + trialDb);
    emit previewDspRequested(cfg);
}

void SoundCalibrationWidget::applyTestChoice(int choice) {
    if (choice == 0) bandAccumDb_[stageIdx_] += (flippedPolarity_ ? -curDeltaDb_ : curDeltaDb_);
    else if (choice == 2) bandAccumDb_[stageIdx_] += (flippedPolarity_ ? curDeltaDb_ : -curDeltaDb_);

    if (subRound_ == 0 && choice != 1) {
        subRound_ = 1;
    } else {
        ++stageIdx_;
        subRound_ = 0;
    }

    if (stageIdx_ >= 6) {
        finalizeProfile();
        return;
    }

    std::mt19937 rng{std::random_device{}()};
    flippedPolarity_ = (rng() % 2) == 0;
    listeningChoice_ = 1;
    optNBtn_->setChecked(true);
    optABtn_->setChecked(false);
    optBBtn_->setChecked(false);
    loadCurrentComparison();
}

void SoundCalibrationWidget::finalizeProfile() {
    resultEq_ = baseEq_;
    resultEq_.enabled = true;
    resultEq_.graphicMode = false;
    QStringList parts;
    for (int s = 0; s < 6; ++s) {
        const double g = std::clamp(bandAccumDb_[s], -6.5, 6.5);
        if (std::abs(g) > 0.15) {
            resultEq_.bands.push_back({true, kStages[s].type, kStages[s].freqHz, g, kStages[s].q, EqChannel::Stereo});
            parts << QString("%1 %2%3 dB").arg(kStages[s].title).arg(g > 0 ? "+" : "").arg(g, 0, 'f', 1);
        }
    }
    // Headroom safety preamp: measure true composite peak (baseline + user preference bands)
    ParametricEq composite;
    composite.configure(resultEq_, 48000, 2);
    double compositePeakDb = 0.0;
    for (int i = 0; i < 40; ++i) {
        const double t = static_cast<double>(i) / 39.0;
        const double f = 20.0 * std::pow(18000.0 / 20.0, t);
        const double mag = composite.compositeMagnitudeDb(f, 48000.0);
        if (mag > compositePeakDb) compositePeakDb = mag;
    }
    if (compositePeakDb > 0.1) {
        resultEq_.preampDb = std::min(resultEq_.preampDb, -(compositePeakDb + 0.5));
    }

    previewCurve_->setEqConfig(resultEq_, 48000);
    summaryLabel_->setText(parts.isEmpty()
        ? QString("Preference matched your baseline flat response — no adjustment needed.")
        : parts.join("   ·   ") + QString("   ·   Preamp %1 dB").arg(resultEq_.preampDb, 0, 'f', 1));

    abPreviewSeg_->setCurrentIndex(1, false);
    DspConfig cfg = savedBaseline_;
    cfg.bitPerfectMode = false;
    cfg.eq = resultEq_;
    emit previewDspRequested(cfg);
    stack_->setCurrentIndex(2);
}

void SoundCalibrationWidget::cancelCalibration() {
    activeTest_ = false;
    stack_->setCurrentIndex(0);
    emit restoreDspRequested();
}

} // namespace harmonious::ui
