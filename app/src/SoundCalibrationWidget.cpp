#include "SoundCalibrationWidget.h"
#include "EqCurveWidget.h"
#include "IconButton.h"
#include "SegmentedSwitchWidget.h"
#include "SettingsStore.h"
#include "Theme.h"
#include "harmonious/dsp/AutoEqParser.h"
#include "harmonious/dsp/ParametricEq.h"

#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>

namespace harmonious::ui {

namespace {
constexpr double kPi = 3.14159265358979323846;

const std::vector<SoundCalibrationWidget::StageSpec> kStudioStages = {
    {"Sub-Bass",        "Compare deep bass weight and rumble. Choose what sounds naturally grounded.",          FilterType::LowShelf,    45.0,    20.0,    85.0, 0.70},
    {"Mid-Bass Punch",  "Focus on kick drums and bass attack. Pick the tighter, more controlled punch.",        FilterType::Peaking,    110.0,    70.0,   190.0, 1.15},
    {"Low-Mid Body",    "Listen to lower vocals, cellos, and rhythm guitars. Avoid muddiness or thinness.",    FilterType::Peaking,    260.0,   170.0,   420.0, 1.10},
    {"Midrange Neutral","Listen to vocal body and acoustic tone. Choose the most honest, uncolored balance.",  FilterType::Peaking,    700.0,   420.0,  1150.0, 1.10},
    {"Vocal Presence",  "Focus on lead vocals and snare snap. Choose clarity and natural intimacy.",           FilterType::Peaking,   1800.0,  1150.0,  2900.0, 1.25},
    {"Upper-Mid Bite",  "Check electric guitars and brass edge. Avoid shoutiness while keeping articulation.", FilterType::Peaking,   3800.0,  2700.0,  5200.0, 1.35},
    {"Detail & Sibilance","Listen to consonants ('s', 't') and cymbals. Pick detail without listener fatigue.",FilterType::Peaking,   6800.0,  5000.0,  9500.0, 1.40},
    {"Air & Extension", "Focus on room ambience and harmonic shimmer above vocals. Pick natural openness.",    FilterType::HighShelf,12500.0,  9000.0, 20000.0, 0.70}
};

const std::vector<SoundCalibrationWidget::StageSpec> kQuickStages = {
    {"Sub-Bass Weight", "Compare low-end depth and rumble. Pick what feels naturally grounded.",    FilterType::LowShelf,    55.0,    20.0,    95.0, 0.70},
    {"Mid-Bass Punch",  "Focus on kick drums and bass attack. Pick the tighter, balanced punch.",   FilterType::Peaking,    135.0,    80.0,   230.0, 1.10},
    {"Warmth & Body",   "Listen to lower vocals and guitars. Pick cleaner warmth without bloat.",   FilterType::Peaking,    320.0,   200.0,   520.0, 1.00},
    {"Vocal Presence",  "Focus on lead vocals and snare clarity. Pick what sounds most intimate.",  FilterType::Peaking,   1800.0,  1100.0,  3100.0, 1.20},
    {"Clarity & Detail","Listen to cymbals and consonants. Pick crispness without harshness.",      FilterType::Peaking,   5500.0,  3800.0,  8500.0, 1.30},
    {"Air & Extension", "Focus on openness and ambience above vocals. Pick the most natural air.",  FilterType::HighShelf,12000.0,  8500.0, 20000.0, 0.70}
};

QString formatHz(double hz) {
    if (hz >= 1000.0) {
        const double khz = hz / 1000.0;
        return QString("%1 kHz").arg(std::abs(khz - std::round(khz)) < 0.05 ? QString::number(std::round(khz), 'f', 0)
                                                                            : QString::number(khz, 'f', 1));
    }
    return QString("%1 Hz").arg(static_cast<int>(std::llround(hz)));
}

QString formatSignedDb(double db) {
    if (std::abs(db) < 0.05) return QStringLiteral("0.0 dB");
    return QString("%1%2 dB").arg(db > 0.0 ? "+" : "").arg(db, 0, 'f', 1);
}

// Writes a lossless 24-bit stereo WAV file.
bool writeWav24(const QString& path, const std::vector<double>& interleaved, uint32_t sampleRate) {
    const uint32_t channels = 2;
    const uint16_t bits = 24;
    const uint16_t blockAlign = channels * (bits / 8);
    const uint32_t byteRate = sampleRate * blockAlign;
    const uint32_t frames = static_cast<uint32_t>(interleaved.size() / 2);
    const uint32_t dataSize = frames * blockAlign;
    const uint32_t riffSize = 36 + dataSize;
    const uint32_t fmtSize = 16;
    const uint16_t pcmFmt = 1;

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write("RIFF", 4); f.write(reinterpret_cast<const char*>(&riffSize), 4);
    f.write("WAVEfmt ", 8); f.write(reinterpret_cast<const char*>(&fmtSize), 4);
    f.write(reinterpret_cast<const char*>(&pcmFmt), 2);
    f.write(reinterpret_cast<const char*>(&channels), 2);
    f.write(reinterpret_cast<const char*>(&sampleRate), 4);
    f.write(reinterpret_cast<const char*>(&byteRate), 4);
    f.write(reinterpret_cast<const char*>(&blockAlign), 2);
    f.write(reinterpret_cast<const char*>(&bits), 2);
    f.write("data", 4); f.write(reinterpret_cast<const char*>(&dataSize), 4);

    QByteArray buf;
    buf.resize(static_cast<int>(dataSize));
    auto* dst = reinterpret_cast<uint8_t*>(buf.data());
    for (size_t i = 0; i < interleaved.size(); ++i) {
        const double s = std::clamp(interleaved[i], -1.0, 1.0);
        const int32_t q = static_cast<int32_t>(std::llround(s * 8388607.0));
        dst[i * 3 + 0] = static_cast<uint8_t>(q & 0xFF);
        dst[i * 3 + 1] = static_cast<uint8_t>((q >> 8) & 0xFF);
        dst[i * 3 + 2] = static_cast<uint8_t>((q >> 16) & 0xFF);
    }
    return f.write(buf) == buf.size();
}

// Lossless 24-bit / 48 kHz rich studio reference loop (full spectrum + vocal formants + transients).
bool generateMusicReferenceWav24(const QString& path) {
    constexpr uint32_t kRate = 48000;
    constexpr uint32_t kSeconds = 12;
    constexpr uint32_t kFrames = kRate * kSeconds;

    std::vector<double> stereo(kFrames * 2, 0.0);
    std::mt19937 rng(421337);
    std::uniform_real_distribution<double> uni(-1.0, 1.0);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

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
        const double env = std::min(1.0, localT / 0.16) * std::min(1.0, (3.0 - localT) / 0.24);

        double pad = 0.0;
        for (int n = 0; n < 4; ++n) {
            const double f = chords[ci][n];
            pad += (0.24 / (n + 1.0)) * (std::sin(2.0 * kPi * f * t)
                                       + 0.32 * std::sin(4.0 * kPi * f * t)
                                       + 0.14 * std::sin(6.0 * kPi * f * t));
        }

        // Gentle vocal-band formant shimmer (800 - 3200 Hz)
        const double formant = (0.045 * std::sin(2.0 * kPi * 1120.0 * t)
                              + 0.032 * std::sin(2.0 * kPi * 1950.0 * t)
                              + 0.018 * std::sin(2.0 * kPi * 3150.0 * t)) * env;

        // Kick pulse (sub & mid-bass punch)
        const double beatT = std::fmod(t, 0.5);
        const double kick = std::exp(-beatT * 22.0) * std::sin(2.0 * kPi * (50.0 + 75.0 * std::exp(-beatT * 30.0)) * beatT);

        // Subtle pink noise bed to excite every frequency band uniformly
        const double white = uni(rng);
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double pink = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.022;
        b6 = white * 0.115926;

        // Crisp hi-hat transient (presence / air / sibilance testing)
        const double hatT = std::fmod(t + 0.25, 0.5);
        const double hat = (hatT < 0.07) ? white * std::exp(-hatT * 62.0) * 0.085 : 0.0;

        double fade = 1.0;
        if (t < 0.08) fade = t / 0.08;
        else if (t > kSeconds - 0.08) fade = (kSeconds - t) / 0.08;

        stereo[i * 2 + 0] = std::clamp((pad * env * 0.52 + formant + kick * 0.24 + pink + hat * 0.85) * fade, -0.90, 0.90);
        stereo[i * 2 + 1] = std::clamp((pad * env * 0.50 + formant * 0.98 + kick * 0.24 + pink * 0.99 + hat * 1.08) * fade, -0.90, 0.90);
    }
    return writeWav24(path, stereo, kRate);
}

// Lossless 24-bit / 48 kHz dual-mono pink noise normalized to -18 dBFS RMS for tonal & center balance tests.
bool generatePinkNoiseWav24(const QString& path) {
    constexpr uint32_t kRate = 48000;
    constexpr uint32_t kSeconds = 10;
    constexpr uint32_t kFrames = kRate * kSeconds;

    std::vector<double> mono(kFrames, 0.0);
    std::mt19937 rng(991007);
    std::uniform_real_distribution<double> uni(-1.0, 1.0);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

    double sumSq = 0.0;
    for (uint32_t i = 0; i < kFrames; ++i) {
        const double white = uni(rng);
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double p = b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362;
        b6 = white * 0.115926;
        mono[i] = p;
        sumSq += p * p;
    }

    const double rms = std::sqrt(sumSq / kFrames);
    const double targetRms = std::pow(10.0, -18.0 / 20.0); // -18 dBFS
    const double gain = rms > 1e-9 ? (targetRms / rms) : 0.1;

    std::vector<double> stereo(kFrames * 2, 0.0);
    for (uint32_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        double fade = 1.0;
        if (t < 0.06) fade = t / 0.06;
        else if (t > kSeconds - 0.06) fade = (kSeconds - t) / 0.06;
        const double s = std::clamp(mono[i] * gain * fade, -0.92, 0.92);
        stereo[i * 2 + 0] = s;
        stereo[i * 2 + 1] = s;
    }
    return writeWav24(path, stereo, kRate);
}

QFrame* makeMetricCell(const QString& label, QLabel** outVal) {
    auto* f = new QFrame();
    auto* lay = new QVBoxLayout(f);
    lay->setContentsMargins(10, 6, 10, 6);
    lay->setSpacing(2);
    auto* k = new QLabel(label);
    k->setObjectName("sectionLabel");
    auto* v = new QLabel("—");
    v->setFont(makeMonoFont(13, true));
    lay->addWidget(k);
    lay->addWidget(v);
    *outVal = v;
    return f;
}
} // namespace

// Clean log-frequency ruler highlighting the active blind test zone (strictly hides boost/cut polarity).
class BandFocusStripWidget : public QWidget {
public:
    explicit BandFocusStripWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(48);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setStages(const std::vector<SoundCalibrationWidget::StageSpec>* stages, int activeIndex) {
        stages_ = stages;
        activeIdx_ = activeIndex;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto& pal = themePalette();
        const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);

        p.setPen(QPen(pal.hairline, 1.0));
        p.setBrush(pal.bgSurface);
        p.drawRoundedRect(r, 8, 8);

        const double left = 18.0;
        const double right = width() - 18.0;
        const double span = std::max(1.0, right - left);
        auto xForHz = [&](double hz) {
            const double t = std::log10(std::clamp(hz, 20.0, 20000.0) / 20.0) / 3.0;
            return left + t * span;
        };

        // Highlight active blind test frequency band
        if (stages_ && activeIdx_ >= 0 && activeIdx_ < static_cast<int>(stages_->size())) {
            const auto& st = (*stages_)[activeIdx_];
            const double x1 = xForHz(st.lowHz);
            const double x2 = xForHz(st.highHz);
            QColor tint = pal.accent;
            tint.setAlpha(44);
            p.setPen(Qt::NoPen);
            p.setBrush(tint);
            p.drawRect(QRectF(x1, 4.0, std::max(4.0, x2 - x1), height() - 8.0));

            p.setPen(QPen(pal.accent, 1.5));
            p.drawLine(QPointF(x1, 4.0), QPointF(x2, 4.0));
            const double xc = xForHz(st.freqHz);
            p.drawLine(QPointF(xc, 4.0), QPointF(xc, 16.0));
        }

        // Completed stage tick markers
        if (stages_) {
            for (int i = 0; i < static_cast<int>(stages_->size()); ++i) {
                const double xc = xForHz((*stages_)[i].freqHz);
                if (i < activeIdx_) {
                    p.setPen(QPen(pal.textSecondary, 1.5));
                    p.drawLine(QPointF(xc, height() - 20.0), QPointF(xc, height() - 12.0));
                } else if (i > activeIdx_) {
                    p.setPen(QPen(pal.hairlineStrong, 1.0));
                    p.drawLine(QPointF(xc, height() - 19.0), QPointF(xc, height() - 14.0));
                }
            }
        }

        // Baseline & ISO ruler labels
        p.setPen(QPen(pal.hairlineStrong, 1.0));
        p.drawLine(QPointF(left, height() - 16.0), QPointF(right, height() - 16.0));

        p.setFont(makeMonoFont(9, false));
        const struct { double hz; const char* lbl; } ticks[] = {
            {20, "20"}, {50, "50"}, {100, "100"}, {250, "250"}, {500, "500"},
            {1000, "1k"}, {2000, "2k"}, {4000, "4k"}, {8000, "8k"}, {16000, "16k"}
        };
        for (const auto& tk : ticks) {
            const double x = xForHz(tk.hz);
            p.setPen(QPen(pal.hairlineStrong, 1.0));
            p.drawLine(QPointF(x, height() - 19.0), QPointF(x, height() - 13.0));
            p.setPen(pal.textMuted);
            p.drawText(QRectF(x - 18.0, height() - 13.0, 36.0, 11.0), Qt::AlignCenter, tk.lbl);
        }
    }

private:
    const std::vector<SoundCalibrationWidget::StageSpec>* stages_ = nullptr;
    int activeIdx_ = 0;
};

SoundCalibrationWidget::SoundCalibrationWidget(LibraryDatabase* db, QWidget* parent)
    : QWidget(parent), db_(db), nam_(new QNetworkAccessManager(this)) {
    activeStages_ = kStudioStages;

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
    auto* sub = new QLabel("ITU-R BS.1770 K-Weighted Blind A/B Calibration");
    sub->setObjectName("subtle");
    hLay->addWidget(sub);
    root->addWidget(hdr);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    root->addWidget(div);

    stack_ = new QStackedWidget();
    buildSetupPage();
    buildTestPage();
    buildResultsPage();
    root->addWidget(stack_, 1);
}

void SoundCalibrationWidget::buildSetupPage() {
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto* p0 = new QWidget();
    auto* lay = new QVBoxLayout(p0);
    lay->setContentsMargins(28, 20, 28, 24);
    lay->setSpacing(14);

    auto* intro = new QLabel(
        "Analytical listening calibration that compares Option A, Neutral, and Option B using ITU-R BS.1770 "
        "K-weighted loudness matching so level differences never skew your judgment.");
    intro->setObjectName("muted");
    intro->setWordWrap(true);
    intro->setMaximumWidth(760);
    lay->addWidget(intro);

    // Card 1: Reference Signal & Protocol
    auto* card = new QFrame();
    card->setObjectName("rackModule");
    card->setMaximumWidth(780);
    auto* cLay = new QVBoxLayout(card);
    cLay->setContentsMargins(20, 16, 20, 16);
    cLay->setSpacing(12);

    auto* protoRow = new QHBoxLayout();
    auto* protoLbl = new QLabel("PRECISION MODE");
    protoLbl->setObjectName("moduleTitle");
    modeSeg_ = new SegmentedSwitchWidget({"Studio Analytical (8-Band · 3-Step)", "Quick (6-Band · 2-Step)"});
    modeSeg_->setCompact(true);
    modeSeg_->setCurrentIndex(0, false);
    connect(modeSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        studioMode_ = (idx == 0);
    });
    protoRow->addWidget(protoLbl);
    protoRow->addStretch();
    protoRow->addWidget(modeSeg_);
    cLay->addLayout(protoRow);

    auto* sep0 = new QFrame(); sep0->setObjectName("hairline"); sep0->setFixedHeight(1);
    cLay->addWidget(sep0);

    auto* srcLbl = new QLabel("REFERENCE AUDIO");
    srcLbl->setObjectName("moduleTitle");
    cLay->addWidget(srcLbl);

    sourceCombo_ = new QComboBox();
    sourceCombo_->addItems({
        "Studio Music Reference (24-bit / 48 kHz, Offline)",
        "Calibrated Pink Noise (-18 dBFS, 24-bit / 48 kHz)",
        "Downloaded Open-Source CC0 Acoustic Sample",
        "Track From My Local Library"
    });
    cLay->addWidget(sourceCombo_);

    trackCombo_ = new QComboBox();
    trackCombo_->setVisible(false);
    cLay->addWidget(trackCombo_);

    auto* dlRow = new QHBoxLayout();
    auto* dlBtn = new IconButton(IconId::Download, "Download CC0 Sample", IconButton::Style::Tonal);
    dlBtn->setFixedHeight(28);
    connect(dlBtn, &IconButton::clicked, this, &SoundCalibrationWidget::downloadOpenReferenceSample);
    downloadStatus_ = new QLabel("Offline 24-bit studio signals work immediately without network access.");
    downloadStatus_->setObjectName("subtle");
    dlRow->addWidget(dlBtn);
    dlRow->addWidget(downloadStatus_, 1);
    cLay->addLayout(dlRow);

    connect(sourceCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        trackCombo_->setVisible(idx == 3);
        if (idx == 3) refreshLibraryTracks();
    });

    auto* sep1 = new QFrame(); sep1->setObjectName("hairline"); sep1->setFixedHeight(1);
    cLay->addWidget(sep1);

    // Reference Target Curve + Headphone Baseline side by side
    auto* targetGrid = new QGridLayout();
    targetGrid->setHorizontalSpacing(14);
    targetGrid->setVerticalSpacing(6);

    auto* tgtLbl = new QLabel("REFERENCE TARGET CURVE");
    tgtLbl->setObjectName("moduleTitle");
    auto* hpLbl = new QLabel("HEADPHONE BASELINE (AUTOEQ)");
    hpLbl->setObjectName("moduleTitle");
    targetGrid->addWidget(tgtLbl, 0, 0);
    targetGrid->addWidget(hpLbl, 0, 1);

    targetCombo_ = new QComboBox();
    const auto targets = CalibrationMath::targetCurves();
    for (const auto& t : targets) {
        targetCombo_->addItem(QString::fromStdString(t.name), QString::fromStdString(t.id));
    }
    targetDescLabel_ = new QLabel(QString::fromStdString(targets.front().description));
    targetDescLabel_->setObjectName("subtle");
    targetDescLabel_->setWordWrap(true);
    connect(targetCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        const auto ts = CalibrationMath::targetCurves();
        if (idx >= 0 && idx < static_cast<int>(ts.size())) {
            targetDescLabel_->setText(QString::fromStdString(ts[idx].description));
        }
    });

    headphoneCombo_ = new QComboBox();
    headphoneCombo_->setEditable(true);
    headphoneCombo_->setInsertPolicy(QComboBox::NoInsert);
    for (const auto& p : AutoEqParser::builtinPresets()) {
        headphoneCombo_->addItem(QString::fromStdString(p.name));
    }
    if (auto* comp = new QCompleter(headphoneCombo_->model(), headphoneCombo_)) {
        comp->setFilterMode(Qt::MatchContains);
        comp->setCaseSensitivity(Qt::CaseInsensitive);
        comp->setCompletionMode(QCompleter::PopupCompletion);
        headphoneCombo_->setCompleter(comp);
    }
    // Prevent double-Harman boost: auto-select Flat / 0 dB Delta target when a Harman-compensated preset is chosen.
    connect(headphoneCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        const QString hpName = headphoneCombo_->currentText();
        if (hpName.contains("Harman", Qt::CaseInsensitive) && targetCombo_->currentIndex() != 0) {
            targetCombo_->setCurrentIndex(0);
            targetDescLabel_->setText(
                "Auto-set to 0 dB Delta (Flat) because the selected AutoEQ preset already targets Harman — "
                "avoids double-counting bass boost.");
        }
    });
    targetGrid->addWidget(targetCombo_, 1, 0);
    targetGrid->addWidget(headphoneCombo_, 1, 1);
    targetGrid->addWidget(targetDescLabel_, 2, 0, 1, 2);
    cLay->addLayout(targetGrid);

    auto* sep2 = new QFrame(); sep2->setObjectName("hairline"); sep2->setFixedHeight(1);
    cLay->addWidget(sep2);

    // L/R Center Balance Trim
    auto* balLbl = new QLabel("L/R CENTER BALANCE TRIM");
    balLbl->setObjectName("moduleTitle");
    cLay->addWidget(balLbl);

    auto* balRow = new QHBoxLayout();
    balRow->setSpacing(10);
    auto* lTag = new QLabel("L"); lTag->setObjectName("mono");
    balanceSlider_ = new QSlider(Qt::Horizontal);
    balanceSlider_->setRange(-30, 30);
    balanceSlider_->setValue(0);
    auto* rTag = new QLabel("R"); rTag->setObjectName("mono");
    balanceValueLabel_ = new QLabel("0.0 dB");
    balanceValueLabel_->setObjectName("mono");
    balanceValueLabel_->setFixedWidth(56);

    connect(balanceSlider_, &QSlider::valueChanged, this, [this](int v) {
        balanceTrimDb_ = static_cast<double>(v) / 10.0;
        balanceValueLabel_->setText(formatSignedDb(balanceTrimDb_));
        if (centerTesting_) {
            DspConfig cfg = savedBaseline_;
            cfg.bitPerfectMode = false;
            cfg.balance = balanceDbToLinear(balanceTrimDb_);
            emit previewDspRequested(cfg);
        }
    });

    auto* resetBalBtn = new QPushButton("Reset");
    resetBalBtn->setFixedHeight(26);
    connect(resetBalBtn, &QPushButton::clicked, this, [this]() {
        balanceSlider_->setValue(0);
    });

    centerTestBtn_ = new QPushButton("Test Center");
    centerTestBtn_->setCheckable(true);
    centerTestBtn_->setFixedHeight(26);
    centerTestBtn_->setToolTip("Play calibrated dual-mono pink noise to center the phantom image");
    connect(centerTestBtn_, &QPushButton::toggled, this, &SoundCalibrationWidget::toggleCenterBalanceTest);

    balRow->addWidget(lTag);
    balRow->addWidget(balanceSlider_, 1);
    balRow->addWidget(rTag);
    balRow->addWidget(balanceValueLabel_);
    balRow->addWidget(resetBalBtn);
    balRow->addWidget(centerTestBtn_);
    cLay->addLayout(balRow);
    lay->addWidget(card);

    auto* startRow = new QHBoxLayout();
    auto* startBtn = new QPushButton("Begin Listening Test");
    startBtn->setFixedHeight(36);
    startBtn->setMinimumWidth(196);
    connect(startBtn, &QPushButton::clicked, this, &SoundCalibrationWidget::startCalibration);
    startRow->addWidget(startBtn);
    startRow->addStretch();
    lay->addLayout(startRow);
    lay->addStretch();

    scroll->setWidget(p0);
    stack_->addWidget(scroll);
}

void SoundCalibrationWidget::buildTestPage() {
    auto* p1 = new QWidget();
    auto* lay = new QVBoxLayout(p1);
    lay->setContentsMargins(28, 18, 28, 22);
    lay->setSpacing(14);

    // Top telemetry row
    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(12);
    roundLabel_ = new QLabel("STAGE 1 OF 8  ·  COARSE (±3.5 dB)");
    roundLabel_->setObjectName("sectionLabel");
    topRow->addWidget(roundLabel_);
    topRow->addStretch();

    kMatchLabel_ = new QLabel("LU-MATCHED · 0.0 dB COMP");
    kMatchLabel_->setObjectName("mono");
    topRow->addWidget(kMatchLabel_);

    switchCountLabel_ = new QLabel("SWITCHED 0×");
    switchCountLabel_->setObjectName("subtle");
    topRow->addWidget(switchCountLabel_);

    backBtn_ = new QPushButton("Back");
    backBtn_->setFixedHeight(26);
    backBtn_->setEnabled(false);
    connect(backBtn_, &QPushButton::clicked, this, &SoundCalibrationWidget::stepBackStage);
    topRow->addWidget(backBtn_);

    auto* cancelBtn = new QPushButton("Cancel");
    cancelBtn->setFixedHeight(26);
    connect(cancelBtn, &QPushButton::clicked, this, &SoundCalibrationWidget::cancelCalibration);
    topRow->addWidget(cancelBtn);
    lay->addLayout(topRow);

    progress_ = new QProgressBar();
    progress_->setRange(0, 24);
    progress_->setValue(0);
    progress_->setTextVisible(false);
    progress_->setFixedHeight(4);
    lay->addWidget(progress_);

    // Blind frequency focus ruler (strictly hides boost vs. cut polarity)
    focusStrip_ = new BandFocusStripWidget();
    focusStrip_->setStages(&activeStages_, 0);
    lay->addWidget(focusStrip_);

    lay->addStretch(1);

    stageTitle_ = new QLabel("Vocal Presence");
    stageTitle_->setFont(makeUiFont(24, QFont::DemiBold));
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
        b->setFixedSize(176, 74);
        b->setIconSizePx(15);
        connect(b, &IconButton::clicked, this, [this, choiceIdx]() { selectChoice(choiceIdx); });
        return b;
    };

    optABtn_ = makeChoiceBtn("[1]  Option A", 0);
    optNBtn_ = makeChoiceBtn("[2]  Neutral", 1);
    optBBtn_ = makeChoiceBtn("[3]  Option B", 2);
    optNBtn_->setChecked(true);
    cardsRow->addWidget(optABtn_);
    cardsRow->addWidget(optNBtn_);
    cardsRow->addWidget(optBBtn_);
    cardsRow->addStretch();
    lay->addLayout(cardsRow);

    auto* confirmRow = new QHBoxLayout();
    confirmRow->addStretch();
    auto* nextBtn = new QPushButton("Lock Preference && Next  [Enter]");
    nextBtn->setFixedHeight(36);
    nextBtn->setMinimumWidth(240);
    connect(nextBtn, &QPushButton::clicked, this, [this]() { applyTestChoice(listeningChoice_); });
    confirmRow->addWidget(nextBtn);
    confirmRow->addStretch();
    lay->addLayout(confirmRow);

    auto* hintLbl = new QLabel("Keys: 1 / 2 / 3 switch blindly  ·  Enter locks preference  ·  Backspace goes back");
    hintLbl->setObjectName("subtle");
    hintLbl->setAlignment(Qt::AlignCenter);
    lay->addWidget(hintLbl);

    lay->addStretch(1);

    // Scoped keyboard shortcuts active only when test page has focus
    auto bindKey = [p1](const char* seq, auto fn) {
        auto* sc = new QShortcut(QKeySequence(QLatin1String(seq)), p1);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(sc, &QShortcut::activated, p1, fn);
    };
    bindKey("1", [this]() { if (activeTest_ && stack_->currentIndex() == 1) selectChoice(0); });
    bindKey("2", [this]() { if (activeTest_ && stack_->currentIndex() == 1) selectChoice(1); });
    bindKey("3", [this]() { if (activeTest_ && stack_->currentIndex() == 1) selectChoice(2); });
    bindKey("Return", [this]() { if (activeTest_ && stack_->currentIndex() == 1) applyTestChoice(listeningChoice_); });
    bindKey("Backspace", [this]() { if (activeTest_ && stack_->currentIndex() == 1) stepBackStage(); });

    stack_->addWidget(p1);
}

void SoundCalibrationWidget::buildResultsPage() {
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto* p2 = new QWidget();
    auto* lay = new QVBoxLayout(p2);
    lay->setContentsMargins(24, 16, 24, 20);
    lay->setSpacing(12);

    auto* topRow = new QHBoxLayout();
    auto* rTitle = new QLabel("Analytical Calibration Profile");
    rTitle->setFont(makeUiFont(17, QFont::DemiBold));
    topRow->addWidget(rTitle);
    topRow->addStretch();

    abPreviewSeg_ = new SegmentedSwitchWidget({"Baseline", "Target", "Calibrated"});
    abPreviewSeg_->setCompact(true);
    abPreviewSeg_->setCurrentIndex(2, false);
    connect(abPreviewSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        DspConfig cfg = savedBaseline_;
        cfg.bitPerfectMode = false;
        cfg.balance = (idx == 2) ? balanceDbToLinear(balanceTrimDb_) : savedBaseline_.balance;
        if (idx == 0) cfg.eq = baseEq_;
        else if (idx == 1) cfg.eq = targetBaseEq_;
        else cfg.eq = resultEq_;
        previewCurve_->setEqConfig(cfg.eq, 48000);
        emit previewDspRequested(cfg);
    });
    topRow->addWidget(abPreviewSeg_);
    lay->addLayout(topRow);

    previewCurve_ = new EqCurveWidget();
    previewCurve_->setMinimumHeight(200);
    lay->addWidget(previewCurve_);

    // Analytical telemetry strip
    auto* metricsCard = new QFrame();
    metricsCard->setObjectName("bandInspector");
    auto* mGrid = new QHBoxLayout(metricsCard);
    mGrid->setContentsMargins(8, 4, 8, 4);
    mGrid->setSpacing(4);
    mGrid->addWidget(makeMetricCell("PEAK BOOST", &metricPeakBoost_));
    mGrid->addWidget(makeMetricCell("MAX CUT", &metricMaxCut_));
    mGrid->addWidget(makeMetricCell("SAFE PREAMP", &metricPreamp_));
    mGrid->addWidget(makeMetricCell("SPECTRAL TILT", &metricTilt_));
    mGrid->addWidget(makeMetricCell("L/R BALANCE", &metricBalance_));
    mGrid->addWidget(makeMetricCell("CONSISTENCY", &metricConsistency_));
    lay->addWidget(metricsCard);

    // Calibration Strength Scaler (0 - 150%)
    auto* strRow = new QHBoxLayout();
    strRow->setSpacing(10);
    auto* strTitle = new QLabel("CALIBRATION STRENGTH");
    strTitle->setObjectName("sectionLabel");
    strengthSlider_ = new QSlider(Qt::Horizontal);
    strengthSlider_->setRange(0, 150);
    strengthSlider_->setValue(100);
    strengthLabel_ = new QLabel("100%");
    strengthLabel_->setObjectName("mono");
    strengthLabel_->setFixedWidth(44);
    connect(strengthSlider_, &QSlider::valueChanged, this, [this](int pct) {
        strengthScale_ = static_cast<double>(pct) / 100.0;
        strengthLabel_->setText(QString("%1%").arg(pct));
        rebuildScaledResult(true);
    });
    strRow->addWidget(strTitle);
    strRow->addWidget(strengthSlider_, 1);
    strRow->addWidget(strengthLabel_);
    lay->addLayout(strRow);

    // Compact per-band breakdown table
    bandTable_ = new QTableWidget(0, 6);
    bandTable_->setHorizontalHeaderLabels({"Band", "Freq", "Q", "Target", "Personal", "Composite"});
    bandTable_->verticalHeader()->hide();
    bandTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    bandTable_->setSelectionMode(QAbstractItemView::NoSelection);
    bandTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < 6; ++c) {
        bandTable_->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    }
    bandTable_->setFixedHeight(214);
    lay->addWidget(bandTable_);

    exportStatusLabel_ = new QLabel();
    exportStatusLabel_->setObjectName("subtle");
    exportStatusLabel_->hide();
    lay->addWidget(exportStatusLabel_);

    // Action bar
    auto* saveRow = new QHBoxLayout();
    saveRow->setSpacing(8);
    profileNameEdit_ = new QLineEdit("Personal Calibration");
    profileNameEdit_->setFixedWidth(230);
    saveRow->addWidget(profileNameEdit_);

    auto* exportBtn = new IconButton(IconId::Export, "Export APO .txt", IconButton::Style::Ghost);
    exportBtn->setFixedHeight(32);
    connect(exportBtn, &IconButton::clicked, this, [this]() {
        const QString name = profileNameEdit_->text().trimmed().isEmpty()
            ? QStringLiteral("Personal Calibration") : profileNameEdit_->text().trimmed();
        const QString out = QFileDialog::getSaveFileName(this, "Export Equalizer APO Profile",
            name + ".txt", "Equalizer APO (*.txt)");
        if (out.isEmpty()) return;
        std::string err;
        if (AutoEqParser::exportFile(out.toStdString(), resultEq_, name.toStdString(), &err)) {
            exportStatusLabel_->setText("Exported APO profile → " + QFileInfo(out).fileName());
        } else {
            exportStatusLabel_->setText("Export failed: " + QString::fromStdString(err));
        }
        exportStatusLabel_->show();
    });
    saveRow->addWidget(exportBtn);

    saveRow->addStretch();

    auto* discardBtn = new QPushButton("Discard");
    discardBtn->setFixedHeight(32);
    connect(discardBtn, &QPushButton::clicked, this, &SoundCalibrationWidget::cancelCalibration);
    saveRow->addWidget(discardBtn);

    auto* applyBtn = new QPushButton("Apply && Save Preset");
    applyBtn->setFixedHeight(32);
    connect(applyBtn, &QPushButton::clicked, this, [this]() {
        const QString name = profileNameEdit_->text().trimmed().isEmpty()
            ? QStringLiteral("Personal Calibration")
            : profileNameEdit_->text().trimmed();
        DspConfig out = savedBaseline_;
        out.bitPerfectMode = false;
        out.balance = balanceDbToLinear(balanceTrimDb_);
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
    saveRow->addWidget(applyBtn);
    lay->addLayout(saveRow);

    scroll->setWidget(p2);
    stack_->addWidget(scroll);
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

double SoundCalibrationWidget::balanceDbToLinear(double db) const {
    if (std::abs(db) < 0.05) return 0.0;
    if (db > 0.0) {
        return std::clamp(1.0 - std::pow(10.0, -db / 20.0), 0.0, 1.0);
    }
    return -std::clamp(1.0 - std::pow(10.0, db / 20.0), 0.0, 1.0);
}

QString SoundCalibrationWidget::ensureOfflineMusicWav() const {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/calibration-samples";
    QDir().mkpath(dir);
    const QString path = dir + "/studio_reference_24b48k.wav";
    if (!QFileInfo::exists(path)) generateMusicReferenceWav24(path);
    return path;
}

QString SoundCalibrationWidget::ensureOfflinePinkNoiseWav() const {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/calibration-samples";
    QDir().mkpath(dir);
    const QString path = dir + "/pink_noise_minus18_24b48k.wav";
    if (!QFileInfo::exists(path)) generatePinkNoiseWav24(path);
    return path;
}

void SoundCalibrationWidget::toggleCenterBalanceTest(bool on) {
    centerTesting_ = on;
    centerTestBtn_->setText(on ? "Stop Center Test" : "Test Center");
    if (on) {
        emit previewAudioRequested(ensureOfflinePinkNoiseWav());
        DspConfig cfg = savedBaseline_;
        cfg.bitPerfectMode = false;
        cfg.balance = balanceDbToLinear(balanceTrimDb_);
        emit previewDspRequested(cfg);
    } else {
        emit restoreDspRequested();
    }
}

void SoundCalibrationWidget::downloadOpenReferenceSample() {
    downloadStatus_->setText("Downloading open-source CC0 reference clip...");
    const QUrl url("https://upload.wikimedia.org/wikipedia/commons/e/eb/Beethoven_Moonlight_1st_movement.ogg");
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, "Harmonious/3.0 (Desktop Audio Calibration)");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);

    QNetworkReply* reply = nam_->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            downloadStatus_->setText("Download failed — built-in 24-bit offline signals remain available.");
            return;
        }
        const QByteArray bytes = reply->readAll();
        if (bytes.size() < 4096) {
            downloadStatus_->setText("Sample invalid — using built-in 24-bit offline studio reference.");
            return;
        }
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/calibration-samples";
        QDir().mkpath(dir);
        const QString path = dir + "/cc0_reference.ogg";
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(bytes);
            downloadedSamplePath_ = path;
            sourceCombo_->setCurrentIndex(2);
            downloadStatus_->setText("CC0 reference sample saved locally.");
        }
    });
}

ParametricEqConfig SoundCalibrationWidget::buildTargetBaselineEq() const {
    ParametricEqConfig eq = baseEq_;
    eq.enabled = true;
    eq.graphicMode = false;
    const auto targets = CalibrationMath::targetCurves();
    const int tidx = std::clamp(targetCombo_->currentIndex(), 0, static_cast<int>(targets.size()) - 1);
    for (const auto& b : targets[tidx].bands) {
        eq.bands.push_back(b);
    }
    return eq;
}

ParametricEqConfig SoundCalibrationWidget::buildCandidateEq(int activeStage, double trialTotalDb, double* outKCompDb) const {
    ParametricEqConfig eq = targetBaseEq_;
    eq.enabled = true;
    eq.graphicMode = false;
    const int count = static_cast<int>(activeStages_.size());
    // Always keep fixed band slots (0.0 dB when neutral) so blind A/Neutral/B toggling
    // never changes eq.bands.size() and causes zero filter-state reset clicks.
    for (int s = 0; s < activeStage && s < count; ++s) {
        eq.bands.push_back({true, activeStages_[s].type, activeStages_[s].freqHz,
                            bandAccumDb_[s], activeStages_[s].q, EqChannel::Stereo});
    }
    if (activeStage >= 0 && activeStage < count) {
        eq.bands.push_back({true, activeStages_[activeStage].type, activeStages_[activeStage].freqHz,
                            trialTotalDb, activeStages_[activeStage].q, EqChannel::Stereo});
    }
    // Exact ITU-R BS.1770 K-weighted loudness compensation (prevents louder = better bias!)
    const double baseLu = CalibrationMath::computeKWeightedLoudnessDeltaDb(targetBaseEq_, 48000);
    const double candLu = CalibrationMath::computeKWeightedLoudnessDeltaDb(eq, 48000);
    const double kComp = -(candLu - baseLu);
    const double safePre = CalibrationMath::computeSafeHeadroomPreampDb(eq, 0.5, 48000);
    eq.preampDb = std::min(kComp, safePre);
    if (outKCompDb) *outKCompDb = kComp;
    return eq;
}

double SoundCalibrationWidget::computeConsistencyPercent() const {
    if (stageRoundDir_.empty()) return 100.0;
    double scoreSum = 0.0;
    int counted = 0;
    for (const auto& dirs : stageRoundDir_) {
        const int r0 = dirs[0];
        const int r1 = dirs[1];
        if (r0 == 0 && r1 == 0) {
            scoreSum += 1.0;
            ++counted;
        } else if (r0 != 0 && r1 != 0) {
            scoreSum += (r0 == r1) ? 1.0 : 0.45;
            ++counted;
        } else if (r0 == 0 || r1 == 0) {
            scoreSum += 0.80;
            ++counted;
        }
    }
    return counted > 0 ? (100.0 * scoreSum / static_cast<double>(counted)) : 100.0;
}

void SoundCalibrationWidget::startCalibration() {
    if (centerTesting_ && centerTestBtn_) {
        centerTestBtn_->setChecked(false);
    }
    activeTest_ = true;
    activeStages_ = studioMode_ ? kStudioStages : kQuickStages;
    stageIdx_ = 0;
    subRound_ = 0;
    switchCount_ = 0;
    bandAccumDb_.assign(activeStages_.size(), 0.0);
    stageRoundDir_.assign(activeStages_.size(), {0, 0, 0});

    baseEq_ = ParametricEqConfig{};
    const QString hpName = headphoneCombo_->currentText();
    for (const auto& p : AutoEqParser::builtinPresets()) {
        if (QString::fromStdString(p.name) == hpName) {
            baseEq_ = p.config;
            break;
        }
    }
    targetBaseEq_ = buildTargetBaselineEq();

    QString refPath;
    const int srcIdx = sourceCombo_->currentIndex();
    if (srcIdx == 1) {
        refPath = ensureOfflinePinkNoiseWav();
    } else if (srcIdx == 2 && QFileInfo::exists(downloadedSamplePath_)) {
        refPath = downloadedSamplePath_;
    } else if (srcIdx == 3 && trackCombo_->count() > 0) {
        refPath = trackCombo_->currentData().toString();
    } else {
        refPath = ensureOfflineMusicWav();
    }
    emit previewAudioRequested(refPath);

    std::mt19937 rng{std::random_device{}()};
    flippedPolarity_ = (rng() % 2) == 0;
    listeningChoice_ = 1;
    optNBtn_->setChecked(true);
    optABtn_->setChecked(false);
    optBBtn_->setChecked(false);

    progress_->setRange(0, static_cast<int>(activeStages_.size()) * (studioMode_ ? 3 : 2));
    stack_->setCurrentIndex(1);
    loadCurrentComparison();
}

void SoundCalibrationWidget::selectChoice(int choice) {
    if (listeningChoice_ != choice) ++switchCount_;
    listeningChoice_ = choice;
    optABtn_->setChecked(choice == 0);
    optNBtn_->setChecked(choice == 1);
    optBBtn_->setChecked(choice == 2);
    loadCurrentComparison();
}

void SoundCalibrationWidget::loadCurrentComparison() {
    const int count = static_cast<int>(activeStages_.size());
    if (stageIdx_ >= count) return;
    const auto& st = activeStages_[stageIdx_];
    const int maxRounds = studioMode_ ? 3 : 2;
    progress_->setValue(stageIdx_ * maxRounds + subRound_);

    if (subRound_ == 0) curDeltaDb_ = 3.5;
    else if (subRound_ == 1) curDeltaDb_ = (stageRoundDir_[stageIdx_][0] == 0 ? 1.5 : 1.75);
    else curDeltaDb_ = 0.75;

    const QString roundName = (subRound_ == 0) ? "COARSE"
                            : (subRound_ == 1) ? "REFINE"
                                               : "PRECISION";
    roundLabel_->setText(QString("STAGE %1 OF %2  ·  %3 (±%4 dB)")
        .arg(stageIdx_ + 1).arg(count).arg(roundName).arg(curDeltaDb_, 0, 'f', subRound_ == 2 ? 2 : 1));
    stageTitle_->setText(QString::fromLatin1(st.title));
    stagePrompt_->setText(QString::fromLatin1(st.prompt));
    switchCountLabel_->setText(QString("SWITCHED %1×").arg(switchCount_));
    backBtn_->setEnabled(stageIdx_ > 0 || subRound_ > 0);
    focusStrip_->setStages(&activeStages_, stageIdx_);

    double trialDb = 0.0;
    if (listeningChoice_ == 0) trialDb = flippedPolarity_ ? -curDeltaDb_ : curDeltaDb_;
    else if (listeningChoice_ == 2) trialDb = flippedPolarity_ ? curDeltaDb_ : -curDeltaDb_;

    double kCompDb = 0.0;
    DspConfig cfg = savedBaseline_;
    cfg.bitPerfectMode = false;
    cfg.balance = balanceDbToLinear(balanceTrimDb_);
    cfg.eq = buildCandidateEq(stageIdx_, bandAccumDb_[stageIdx_] + trialDb, &kCompDb);
    kMatchLabel_->setText(QString("LU-MATCHED · %1").arg(formatSignedDb(kCompDb)));
    emit previewDspRequested(cfg);
}

void SoundCalibrationWidget::applyTestChoice(int choice) {
    int dir = 0;
    if (choice == 0) dir = flippedPolarity_ ? -1 : 1;
    else if (choice == 2) dir = flippedPolarity_ ? 1 : -1;

    stageRoundDir_[stageIdx_][subRound_] = dir;
    bandAccumDb_[stageIdx_] += static_cast<double>(dir) * curDeltaDb_;

    const int maxRounds = studioMode_ ? 3 : 2;
    if (subRound_ + 1 < maxRounds) {
        ++subRound_;
    } else {
        ++stageIdx_;
        subRound_ = 0;
    }

    if (stageIdx_ >= static_cast<int>(activeStages_.size())) {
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

void SoundCalibrationWidget::stepBackStage() {
    auto deltaForRound = [&](int stIdx, int rIdx) -> double {
        if (rIdx == 0) return 3.5;
        if (rIdx == 1) return (stageRoundDir_[stIdx][0] == 0 ? 1.5 : 1.75);
        return 0.75;
    };
    const int maxRounds = studioMode_ ? 3 : 2;
    if (subRound_ > 0) {
        --subRound_;
        // Preserve prior rounds' contributions — undo only the stepped-back round.
        const double undone = static_cast<double>(stageRoundDir_[stageIdx_][subRound_])
                            * deltaForRound(stageIdx_, subRound_);
        bandAccumDb_[stageIdx_] -= undone;
        stageRoundDir_[stageIdx_][subRound_] = 0;
    } else if (stageIdx_ > 0) {
        --stageIdx_;
        subRound_ = maxRounds - 1;
        const double undone = static_cast<double>(stageRoundDir_[stageIdx_][subRound_])
                            * deltaForRound(stageIdx_, subRound_);
        bandAccumDb_[stageIdx_] -= undone;
        stageRoundDir_[stageIdx_][subRound_] = 0;
    } else {
        return;
    }
    listeningChoice_ = 1;
    optNBtn_->setChecked(true);
    optABtn_->setChecked(false);
    optBBtn_->setChecked(false);
    loadCurrentComparison();
}

void SoundCalibrationWidget::finalizeProfile() {
    exportStatusLabel_->hide();
    strengthScale_ = 1.0;
    strengthSlider_->setValue(100);
    strengthLabel_->setText("100%");
    abPreviewSeg_->setCurrentIndex(2, false);
    rebuildScaledResult(true);
    stack_->setCurrentIndex(2);
}

void SoundCalibrationWidget::rebuildScaledResult(bool emitPreview) {
    resultEq_ = targetBaseEq_;
    resultEq_.enabled = true;
    resultEq_.graphicMode = false;

    const int count = static_cast<int>(activeStages_.size());
    bandTable_->setRowCount(count);
    const auto targets = CalibrationMath::targetCurves();
    const int tidx = std::clamp(targetCombo_->currentIndex(), 0, static_cast<int>(targets.size()) - 1);

    // First build the complete composite result EQ so column 5 reports true evaluated magnitude.
    for (int s = 0; s < count; ++s) {
        const auto& st = activeStages_[s];
        const double personal = std::clamp(bandAccumDb_[s], -6.5, 6.5) * strengthScale_;
        if (std::abs(personal) > 0.05) {
            resultEq_.bands.push_back({true, st.type, st.freqHz, personal, st.q, EqChannel::Stereo});
        }
    }
    ParametricEq evalEq;
    evalEq.configure(resultEq_, 48000, 2);

    ParametricEq tgtEq;
    if (!targets[tidx].bands.empty()) {
        ParametricEqConfig tc;
        tc.enabled = true;
        tc.bands = targets[tidx].bands;
        tgtEq.configure(tc, 48000, 2);
    }

    for (int s = 0; s < count; ++s) {
        const auto& st = activeStages_[s];
        const double personal = std::clamp(bandAccumDb_[s], -6.5, 6.5) * strengthScale_;
        const double targetAtF = targets[tidx].bands.empty() ? 0.0 : tgtEq.compositeMagnitudeDbForChannel(st.freqHz, 48000.0, 0);
        const double composite = evalEq.compositeMagnitudeDbForChannel(st.freqHz, 48000.0, 0);

        auto setCell = [&](int col, const QString& text, bool mono = false) {
            auto* it = new QTableWidgetItem(text);
            if (mono) it->setFont(makeMonoFont(11, false));
            it->setTextAlignment(col == 0 ? (Qt::AlignLeft | Qt::AlignVCenter) : (Qt::AlignRight | Qt::AlignVCenter));
            bandTable_->setItem(s, col, it);
        };
        setCell(0, QString::fromLatin1(st.title));
        setCell(1, formatHz(st.freqHz), true);
        setCell(2, QString::number(st.q, 'f', 2), true);
        setCell(3, formatSignedDb(targetAtF), true);
        setCell(4, formatSignedDb(personal), true);
        setCell(5, formatSignedDb(composite), true);
    }

    const CalibrationMetrics m = CalibrationMath::analyzeCurve(resultEq_, 0.5, 48000);
    resultEq_.preampDb = m.safePreampDb;

    metricPeakBoost_->setText(formatSignedDb(m.peakBoostDb));
    metricMaxCut_->setText(formatSignedDb(m.maxCutDb));
    metricPreamp_->setText(formatSignedDb(m.safePreampDb));
    metricTilt_->setText(QString("%1%2 dB/oct").arg(m.spectralTiltDbPerOct > 0.05 ? "+" : "")
                             .arg(m.spectralTiltDbPerOct, 0, 'f', 2));
    metricBalance_->setText(formatSignedDb(balanceTrimDb_));
    metricConsistency_->setText(QString("%1%").arg(std::llround(computeConsistencyPercent())));

    previewCurve_->setEqConfig(resultEq_, 48000);
    if (emitPreview) {
        DspConfig cfg = savedBaseline_;
        cfg.bitPerfectMode = false;
        cfg.balance = balanceDbToLinear(balanceTrimDb_);
        cfg.eq = resultEq_;
        emit previewDspRequested(cfg);
    }
}

void SoundCalibrationWidget::cancelCalibration() {
    if (centerTesting_ && centerTestBtn_) centerTestBtn_->setChecked(false);
    activeTest_ = false;
    stack_->setCurrentIndex(0);
    emit restoreDspRequested();
}

void SoundCalibrationWidget::resetToSetup() {
    activeTest_ = false;
    stack_->setCurrentIndex(0);
}

void SoundCalibrationWidget::showSmokeActiveTest() {
    activeStages_ = kStudioStages;
    studioMode_ = true;
    stageIdx_ = 4;
    subRound_ = 1;
    switchCount_ = 7;
    bandAccumDb_.assign(activeStages_.size(), 0.0);
    bandAccumDb_[0] = 2.0;
    bandAccumDb_[1] = -1.0;
    bandAccumDb_[2] = 0.5;
    bandAccumDb_[3] = -0.5;
    stageRoundDir_.assign(activeStages_.size(), {1, 1, 0});
    baseEq_ = ParametricEqConfig{};
    targetBaseEq_ = buildTargetBaselineEq();
    progress_->setRange(0, 24);
    stack_->setCurrentIndex(1);
    loadCurrentComparison();
}

void SoundCalibrationWidget::showSmokeResults() {
    activeStages_ = kStudioStages;
    studioMode_ = true;
    bandAccumDb_ = {2.5, 1.0, -0.8, 0.0, 1.75, -1.25, -0.5, 1.5};
    stageRoundDir_ = {{1,1,1}, {1,1,0}, {-1,-1,0}, {0,0,0}, {1,1,1}, {-1,1,-1}, {-1,-1,0}, {1,1,0}};
    balanceTrimDb_ = 0.3;
    baseEq_ = ParametricEqConfig{};
    targetCombo_->setCurrentIndex(1); // Harman Over-Ear (2018)
    targetBaseEq_ = buildTargetBaselineEq();
    finalizeProfile();
}

} // namespace harmonious::ui
