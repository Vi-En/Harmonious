#pragma once

#include "harmonious/core/AudioFormat.h"

#include <QDialog>
#include <QLabel>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>

namespace harmonious::ui {

// Live-updating non-modal Signal Path Inspector (DAC chip, ALSA msbits, mixer dB, latency & XRUNs).
class SignalPathDialog : public QDialog {
    Q_OBJECT
public:
    explicit SignalPathDialog(const SignalPathSnapshot& snapshot,
                              std::function<SignalPathSnapshot()> liveProvider = {},
                              QWidget* parent = nullptr);

    void updateSnapshot(const SignalPathSnapshot& snapshot);

private:
    void rebuildStages(const SignalPathSnapshot& snapshot);

    std::function<SignalPathSnapshot()> liveProvider_;
    QTimer* refreshTimer_ = nullptr;
    QLabel* headerLabel_ = nullptr;
    QLabel* hwSummaryLabel_ = nullptr;
    QWidget* headerLed_ = nullptr;
    QVBoxLayout* listLayout_ = nullptr;
};

} // namespace harmonious::ui
