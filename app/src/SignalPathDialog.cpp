#include "SignalPathDialog.h"
#include "Motion.h"
#include "Theme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace harmonious::ui {

namespace {
class StatusLedWidget : public QWidget {
public:
    explicit StatusLedWidget(const QColor& col, QWidget* parent = nullptr)
        : QWidget(parent), col_(col) {
        setFixedSize(12, 12);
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
        setFixedHeight(16);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(QPen(themePalette().hairlineStrong, 1.0));
        p.drawLine(QPointF(21.5, 0.0), QPointF(21.5, height()));
    }
};
} // namespace

SignalPathDialog::SignalPathDialog(const SignalPathSnapshot& snapshot, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle("Signal Path");
    resize(420, 480);

    const auto& pal = themePalette();
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 20, 20, 18);
    root->setSpacing(12);

    auto* hdrRow = new QHBoxLayout();
    hdrRow->setSpacing(8);
    const QColor hdrCol = snapshot.bitPerfectActive ? pal.accentBitPerfect : pal.accent;
    hdrRow->addWidget(new StatusLedWidget(hdrCol));
    auto* header = new QLabel(snapshot.bitPerfectActive ? "Bit-Perfect Path" : "64-Bit DSP Path");
    header->setObjectName("viewTitle");
    hdrRow->addWidget(header);
    hdrRow->addStretch();
    root->addLayout(hdrRow);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    root->addWidget(div);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    SmoothScrollFilter::attach(scroll);

    auto* container = new QWidget();
    auto* list = new QVBoxLayout(container);
    list->setSpacing(0);
    list->setContentsMargins(0, 4, 0, 4);

    for (size_t i = 0; i < snapshot.stages.size(); ++i) {
        const auto& st = snapshot.stages[i];
        auto* card = new QFrame();
        card->setObjectName("rackModule");
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(16, 12, 16, 12);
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
        list->addWidget(card);

        if (i + 1 < snapshot.stages.size()) {
            list->addWidget(new ConnectorLineWidget());
        }
    }

    list->addStretch();
    scroll->setWidget(container);
    root->addWidget(scroll, 1);

    auto* closeBtn = new QPushButton("Close");
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    root->addWidget(closeBtn, 0, Qt::AlignRight);
}

} // namespace harmonious::ui
