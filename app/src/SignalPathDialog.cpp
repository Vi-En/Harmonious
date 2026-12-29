#include "SignalPathDialog.h"
#include "Motion.h"
#include "Theme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>

namespace harmonious::ui {

namespace {
class StatusLedWidget : public QWidget {
public:
    explicit StatusLedWidget(const QColor& col, QWidget* parent = nullptr)
        : QWidget(parent), col_(col) {
        setFixedSize(12, 12);
    }
    void setColor(const QColor& col) {
        if (col_ == col) return;
        col_ = col;
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(col_);
        p.drawEllipse(QPointF(6.0, 6.0), 3.6, 3.6);
    }
private:
    QColor col_;
};

class ConnectorLineWidget : public QWidget {
public:
    explicit ConnectorLineWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(14);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(QPen(themePalette().hairlineStrong, 1.0));
        p.drawLine(QPointF(21.5, 0.0), QPointF(21.5, height()));
    }
};
} // namespace

SignalPathDialog::SignalPathDialog(const SignalPathSnapshot& snapshot,
                                   std::function<SignalPathSnapshot()> liveProvider,
                                   QWidget* parent)
    : QDialog(parent), liveProvider_(std::move(liveProvider)) {
    setWindowTitle("Signal Path Inspector");
    resize(496, 540);
    setModal(false);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 20, 20, 18);
    root->setSpacing(10);

    auto* hdrRow = new QHBoxLayout();
    hdrRow->setSpacing(8);
    headerLed_ = new StatusLedWidget(themePalette().accent);
    hdrRow->addWidget(headerLed_);
    headerLabel_ = new QLabel("Signal Path");
    headerLabel_->setObjectName("viewTitle");
    hdrRow->addWidget(headerLabel_);
    hdrRow->addStretch();
    root->addLayout(hdrRow);

    hwSummaryLabel_ = new QLabel();
    hwSummaryLabel_->setObjectName("mono");
    hwSummaryLabel_->setWordWrap(true);
    root->addWidget(hwSummaryLabel_);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    root->addWidget(div);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    SmoothScrollFilter::attach(scroll);

    auto* container = new QWidget();
    listLayout_ = new QVBoxLayout(container);
    listLayout_->setSpacing(0);
    listLayout_->setContentsMargins(0, 4, 0, 4);
    scroll->setWidget(container);
    root->addWidget(scroll, 1);

    auto* closeBtn = new QPushButton("Close");
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);
    root->addWidget(closeBtn, 0, Qt::AlignRight);

    updateSnapshot(snapshot);

    if (liveProvider_) {
        refreshTimer_ = new QTimer(this);
        refreshTimer_->setInterval(500);
        connect(refreshTimer_, &QTimer::timeout, this, [this]() {
            if (isVisible() && liveProvider_) updateSnapshot(liveProvider_());
        });
        refreshTimer_->start();
    }
}

void SignalPathDialog::updateSnapshot(const SignalPathSnapshot& snapshot) {
    const auto& pal = themePalette();
    const QColor hdrCol = snapshot.bitPerfectActive ? pal.accentBitPerfect : pal.accent;
    static_cast<StatusLedWidget*>(headerLed_)->setColor(hdrCol);
    headerLabel_->setText(snapshot.bitPerfectActive ? "Bit-Perfect Path" : "64-Bit DSP Path");

    QStringList hwParts;
    if (!snapshot.dacModel.empty()) {
        QString d = QString::fromStdString(snapshot.dacModel);
        if (!snapshot.dacChip.empty()) d += QString(" (%1)").arg(QString::fromStdString(snapshot.dacChip));
        hwParts << d;
    }
    if (snapshot.output.significantBits > 0) {
        hwParts << QString("HW %1-bit").arg(snapshot.output.significantBits);
    }
    if (snapshot.hardwareVolumeActive) {
        hwParts << QString("Mixer %1: %2 dB")
            .arg(snapshot.mixerControlName.empty() ? "DAC" : QString::fromStdString(snapshot.mixerControlName))
            .arg(snapshot.hardwareVolumeDb, 0, 'f', 1);
    }
    hwParts << QString("Lat %1 ms").arg(snapshot.latencyMs, 0, 'f', 1);
    hwParts << QString("XRUN %1").arg(snapshot.xruns);
    hwSummaryLabel_->setText(hwParts.join("  ·  "));

    rebuildStages(snapshot);
}

void SignalPathDialog::rebuildStages(const SignalPathSnapshot& snapshot) {
    while (auto* item = listLayout_->takeAt(0)) {
        if (auto* w = item->widget()) w->deleteLater();
        delete item;
    }

    const auto& pal = themePalette();
    for (size_t i = 0; i < snapshot.stages.size(); ++i) {
        const auto& st = snapshot.stages[i];
        auto* card = new QFrame();
        card->setObjectName("rackModule");
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(16, 10, 16, 10);
        row->setSpacing(12);

        const QColor dc = (st.quality == SignalQuality::BitPerfect) ? pal.accentBitPerfect
                        : (st.quality == SignalQuality::Lossy)      ? pal.accentClip
                                                                    : pal.accent;
        row->addWidget(new StatusLedWidget(dc), 0, Qt::AlignTop);

        auto* txtCol = new QVBoxLayout();
        txtCol->setSpacing(2);
        auto* title = new QLabel(QString::fromStdString(st.name));
        title->setFont(makeUiFont(13, QFont::DemiBold));
        auto* detail = new QLabel(QString::fromStdString(st.detail));
        detail->setObjectName("muted");
        detail->setWordWrap(true);
        txtCol->addWidget(title);
        txtCol->addWidget(detail);
        row->addLayout(txtCol, 1);
        listLayout_->addWidget(card);

        if (i + 1 < snapshot.stages.size()) {
            listLayout_->addWidget(new ConnectorLineWidget());
        }
    }
    listLayout_->addStretch();
}

} // namespace harmonious::ui
