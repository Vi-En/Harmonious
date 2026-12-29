#include "QueuePanelWidget.h"
#include "AnimatedStackWidget.h"
#include "IconButton.h"
#include "LyricsWidget.h"
#include "Motion.h"
#include "SegmentedSwitchWidget.h"
#include "SpectrumMeterWidget.h"
#include "Theme.h"

#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QMimeData>
#include <QPushButton>
#include <QVBoxLayout>

namespace harmonious::ui {

QueuePanelWidget::QueuePanelWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumWidth(0);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    auto* frame = new QFrame();
    frame->setObjectName("inspectorPane");
    auto* lay = new QVBoxLayout(frame);
    lay->setContentsMargins(16, 12, 16, 14);
    lay->setSpacing(12);

    // Top sliding segmented tabs: Queue | Lyrics | Scope
    tabSwitch_ = new SegmentedSwitchWidget({"Queue", "Lyrics", "Scope"});
    tabSwitch_->setCompact(true);
    auto* tabRow = new QHBoxLayout();
    tabRow->setContentsMargins(0, 0, 0, 0);
    tabRow->addWidget(tabSwitch_, 1);
    lay->addLayout(tabRow);

    // Compact track context row (eliminates redundant giant 210px placeholder art box!)
    auto* ctxRow = new QHBoxLayout();
    ctxRow->setSpacing(4);
    auto* metaCol = new QVBoxLayout();
    metaCol->setSpacing(1);
    titleLabel_ = new QLabel("Nothing playing");
    titleLabel_->setFont(makeUiFont(12, QFont::DemiBold));
    techLabel_ = new QLabel("Ready");
    techLabel_->setObjectName("mono");
    techLabel_->setStyleSheet("");
    metaCol->addWidget(titleLabel_);
    metaCol->addWidget(techLabel_);
    ctxRow->addLayout(metaCol, 1);

    favBtn_ = new IconButton(IconId::Heart);
    favBtn_->setCheckedIconId(IconId::HeartFilled);
    favBtn_->setCheckable(true);
    favBtn_->setFixedSize(26, 26);
    favBtn_->setIconSizePx(14);
    favBtn_->setToolTip("Favorite");
    connect(favBtn_, &IconButton::clicked, this, &QueuePanelWidget::favoriteClicked);

    auto* bmBtn = new IconButton(IconId::Bookmark);
    bmBtn->setFixedSize(26, 26);
    bmBtn->setIconSizePx(14);
    bmBtn->setToolTip("Bookmark current position");
    connect(bmBtn, &IconButton::clicked, this, &QueuePanelWidget::bookmarkClicked);

    auto* tagBtn = new IconButton(IconId::Tag);
    tagBtn->setFixedSize(26, 26);
    tagBtn->setIconSizePx(14);
    tagBtn->setToolTip("Edit tags & embedded lyrics");
    connect(tagBtn, &IconButton::clicked, this, &QueuePanelWidget::editTagsClicked);

    auto* expBtn = new IconButton(IconId::Expand);
    expBtn->setFixedSize(26, 26);
    expBtn->setIconSizePx(14);
    expBtn->setToolTip("Focus Lyrics Overlay (Ctrl+L)");
    connect(expBtn, &IconButton::clicked, this, &QueuePanelWidget::expandLyricsRequested);

    ctxRow->addWidget(favBtn_);
    ctxRow->addWidget(bmBtn);
    ctxRow->addWidget(tagBtn);
    ctxRow->addWidget(expBtn);
    lay->addLayout(ctxRow);

    // Compact live monochrome phosphor meter (always visible on Queue & Lyrics)
    meterWidget_ = new SpectrumMeterWidget();
    meterWidget_->setFixedHeight(144);
    connect(meterWidget_, &SpectrumMeterWidget::clipResetRequested,
            this, &QueuePanelWidget::clipResetRequested);
    lay->addWidget(meterWidget_);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    lay->addWidget(div);

    // Animated content stack
    tabStack_ = new AnimatedStackWidget();

    // 0: Queue
    auto* qPage = new QWidget();
    auto* qLay = new QVBoxLayout(qPage);
    qLay->setContentsMargins(0, 0, 0, 0);
    qLay->setSpacing(8);

    auto* qHeader = new QHBoxLayout();
    auto* qTitle = new QLabel("UP NEXT");
    qTitle->setObjectName("sectionLabel");
    qHeader->addWidget(qTitle);
    qHeader->addStretch();

    auto* upBtn = new IconButton(IconId::ChevronUp);
    upBtn->setFixedSize(24, 24);
    upBtn->setIconSizePx(13);
    upBtn->setToolTip("Move up");
    connect(upBtn, &IconButton::clicked, this, [this]() {
        if (queueList_->currentRow() > 0) emit moveItemUp(queueList_->currentRow());
    });
    auto* dnBtn = new IconButton(IconId::ChevronDown);
    dnBtn->setFixedSize(24, 24);
    dnBtn->setIconSizePx(13);
    dnBtn->setToolTip("Move down");
    connect(dnBtn, &IconButton::clicked, this, [this]() {
        if (queueList_->currentRow() >= 0 && queueList_->currentRow() + 1 < queueList_->count())
            emit moveItemDown(queueList_->currentRow());
    });
    auto* rmBtn = new IconButton(IconId::Close);
    rmBtn->setFixedSize(24, 24);
    rmBtn->setIconSizePx(12);
    rmBtn->setToolTip("Remove");
    connect(rmBtn, &IconButton::clicked, this, [this]() {
        if (queueList_->currentRow() >= 0) emit removeItem(queueList_->currentRow());
    });
    qHeader->addWidget(upBtn);
    qHeader->addWidget(dnBtn);
    qHeader->addWidget(rmBtn);
    qLay->addLayout(qHeader);

    // Compact Playlist Stem Auto-Mix control strip
    auto* amRow = new QHBoxLayout();
    amRow->setSpacing(4);
    autoMixBtn_ = new QPushButton("Auto-Mix");
    autoMixBtn_->setObjectName("stripBtn");
    autoMixBtn_->setCheckable(true);
    autoMixBtn_->setFixedSize(64, 24);
    autoMixBtn_->setStyleSheet("QPushButton { padding: 0px 4px; font-size: 11px; }");
    autoMixBtn_->setToolTip("Beat- and key-matched stem transitions between queue tracks");

    autoMixStyleCombo_ = new QComboBox();
    autoMixStyleCombo_->setFixedHeight(24);
    autoMixStyleCombo_->setStyleSheet("QComboBox { padding: 0px 6px; font-size: 11px; }");
    autoMixStyleCombo_->addItem("Vocal→Inst", 0);
    autoMixStyleCombo_->addItem("Bass Swap", 1);
    autoMixStyleCombo_->addItem("Smooth", 2);
    autoMixStyleCombo_->addItem("Beat Fade", 3);

    autoMixDurCombo_ = new QComboBox();
    autoMixDurCombo_->setFixedSize(62, 24);
    autoMixDurCombo_->setStyleSheet("QComboBox { padding: 0px 6px; font-size: 11px; }");
    autoMixDurCombo_->addItem("8s", 8.0);
    autoMixDurCombo_->addItem("10s", 10.0);
    autoMixDurCombo_->addItem("12s", 12.0);
    autoMixDurCombo_->addItem("16s", 16.0);
    autoMixDurCombo_->setCurrentIndex(1);

    auto emitAm = [this]() {
        if (updatingAutoMix_) return;
        emit autoMixConfigChanged(autoMixBtn_->isChecked(),
                                  autoMixStyleCombo_->currentData().toInt(),
                                  autoMixDurCombo_->currentData().toDouble());
    };
    connect(autoMixBtn_, &QPushButton::toggled, this, emitAm);
    connect(autoMixStyleCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, emitAm);
    connect(autoMixDurCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, emitAm);

    amRow->addWidget(autoMixBtn_);
    amRow->addWidget(autoMixStyleCombo_, 1);
    amRow->addWidget(autoMixDurCombo_);
    qLay->addLayout(amRow);

    autoMixStatusLabel_ = new QLabel();
    autoMixStatusLabel_->setObjectName("mono");
    autoMixStatusLabel_->hide();
    qLay->addWidget(autoMixStatusLabel_);

    queueList_ = new QListWidget();
    queueList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    queueList_->setAcceptDrops(true);
    queueList_->viewport()->setAcceptDrops(true);
    queueList_->setDropIndicatorShown(true);
    queueList_->installEventFilter(this);
    queueList_->viewport()->installEventFilter(this);
    SmoothScrollFilter::attach(queueList_);
    connect(queueList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) {
        emit queueItemActivated(queueList_->currentRow());
    });
    qLay->addWidget(queueList_, 1);

    auto* qFooter = new QHBoxLayout();
    qFooter->setSpacing(6);
    auto* savePlBtn = new QPushButton("Save Playlist");
    connect(savePlBtn, &QPushButton::clicked, this, &QueuePanelWidget::saveAsPlaylistRequested);
    auto* clrBtn = new QPushButton("Clear");
    connect(clrBtn, &QPushButton::clicked, this, &QueuePanelWidget::clearQueueRequested);
    qFooter->addWidget(savePlBtn, 1);
    qFooter->addWidget(clrBtn);
    qLay->addLayout(qFooter);
    tabStack_->addWidget(qPage);

    // 1: Lyrics
    lyricsWidget_ = new LyricsWidget(false);
    connect(lyricsWidget_, &LyricsWidget::seekRequested, this, &QueuePanelWidget::seekRequested);
    tabStack_->addWidget(lyricsWidget_);

    // 2: Expanded Scope
    auto* sPage = new QWidget();
    auto* sLay = new QVBoxLayout(sPage);
    sLay->setContentsMargins(0, 0, 0, 0);
    sLay->setSpacing(10);
    scopeBigWidget_ = new SpectrumMeterWidget();
    scopeBigWidget_->setDisplayMode(SpectrumMeterWidget::Phase);
    scopeBigWidget_->setMinimumHeight(230);
    connect(scopeBigWidget_, &SpectrumMeterWidget::clipResetRequested,
            this, &QueuePanelWidget::clipResetRequested);
    sLay->addWidget(scopeBigWidget_);
    phaseMetaLabel_ = new QLabel("Correlation  +0.00   ·   Peak  −∞ dB");
    phaseMetaLabel_->setObjectName("mono");
    phaseMetaLabel_->setAlignment(Qt::AlignCenter);
    sLay->addWidget(phaseMetaLabel_);
    sLay->addStretch();
    tabStack_->addWidget(sPage);

    connect(tabSwitch_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        tabStack_->setCurrentIndexAnimated(idx);
        meterWidget_->setVisible(idx != 2);
    });

    lay->addWidget(tabStack_, 1);
    outer->addWidget(frame);
}

void QueuePanelWidget::setNowPlaying(const TrackRecord& track, const QPixmap&) {
    const QFontMetrics fm(titleLabel_->font());
    titleLabel_->setText(fm.elidedText(QString::fromStdString(track.displayTitle()), Qt::ElideRight, 154));
    techLabel_->setText(QString::fromStdString(track.formatBadge()));
    if (favBtn_) {
        favBtn_->setActiveColor(themePalette().accent);
        favBtn_->setChecked(track.favorite);
    }
}

void QueuePanelWidget::setQueue(const std::vector<TrackRecord>& tracks, int currentIndex) {
    const auto& pal = themePalette();
    queueList_->clear();
    for (int i = 0; i < static_cast<int>(tracks.size()); ++i) {
        const auto& t = tracks[i];
        const QString num = QString("%1").arg(i + 1, 2, 10, QLatin1Char(' '));
        auto* item = new QListWidgetItem(
            num + "   " + QString::fromStdString(t.displayTitle()) + " — " + QString::fromStdString(t.displayArtist()));
        if (i == currentIndex) {
            item->setFont(makeUiFont(12, QFont::DemiBold));
            item->setForeground(pal.accent);
        } else {
            item->setFont(makeUiFont(12, QFont::Normal));
            item->setForeground(pal.textPrimary);
        }
        queueList_->addItem(item);
    }
    if (currentIndex >= 0 && currentIndex < queueList_->count()) {
        queueList_->setCurrentRow(currentIndex);
    }
}

void QueuePanelWidget::setMeterSnapshot(const MeterSnapshot& snap) {
    if (meterWidget_ && meterWidget_->isVisible()) meterWidget_->setSnapshot(snap);
    if (scopeBigWidget_ && scopeBigWidget_->isVisible()) {
        scopeBigWidget_->setSnapshot(snap);
        const float maxPk = std::max(snap.peakDb[0], snap.peakDb[1]);
        phaseMetaLabel_->setText(QString("Correlation  %1%2   ·   Peak  %3 dB")
                                     .arg(snap.stereoCorrelation >= 0.0f ? "+" : "")
                                     .arg(snap.stereoCorrelation, 0, 'f', 2)
                                     .arg(maxPk, 0, 'f', 1));
    }
}

void QueuePanelWidget::decayMetersToSilence() {
    if (meterWidget_) meterWidget_->decayToSilence();
    if (scopeBigWidget_) scopeBigWidget_->decayToSilence();
}

void QueuePanelWidget::setScopeDisplayMode(int mode) {
    if (meterWidget_) {
        meterWidget_->setDisplayMode(static_cast<SpectrumMeterWidget::Mode>(std::clamp(mode, 0, 4)));
    }
    if (scopeBigWidget_) {
        scopeBigWidget_->setDisplayMode(static_cast<SpectrumMeterWidget::Mode>(std::clamp(mode, 0, 4)));
    }
}

void QueuePanelWidget::setLyrics(const LyricsDocument& doc, const QString& trackTitle) {
    if (lyricsWidget_) lyricsWidget_->setLyrics(doc, trackTitle);
}

void QueuePanelWidget::updateLyricPosition(double posSec) {
    if (lyricsWidget_) lyricsWidget_->updatePosition(posSec);
}

void QueuePanelWidget::setAutoMixState(bool enabled, int style, double durSec) {
    updatingAutoMix_ = true;
    if (autoMixBtn_) autoMixBtn_->setChecked(enabled);
    if (autoMixStyleCombo_) {
        const int idx = autoMixStyleCombo_->findData(std::clamp(style, 0, 3));
        if (idx >= 0) autoMixStyleCombo_->setCurrentIndex(idx);
    }
    if (autoMixDurCombo_) {
        int best = 1;
        double bestDiff = 999.0;
        for (int i = 0; i < autoMixDurCombo_->count(); ++i) {
            const double d = std::abs(autoMixDurCombo_->itemData(i).toDouble() - durSec);
            if (d < bestDiff) { bestDiff = d; best = i; }
        }
        autoMixDurCombo_->setCurrentIndex(best);
    }
    if (!enabled && autoMixStatusLabel_) autoMixStatusLabel_->hide();
    updatingAutoMix_ = false;
}

void QueuePanelWidget::setAutoMixStatus(const QString& text, bool active) {
    if (!autoMixStatusLabel_) return;
    if (text.isEmpty()) {
        autoMixStatusLabel_->hide();
        return;
    }
    const QFontMetrics fm(autoMixStatusLabel_->font());
    autoMixStatusLabel_->setText(fm.elidedText(text, Qt::ElideRight, std::max(120, width() - 36)));
    autoMixStatusLabel_->setStyleSheet(active
        ? QString("color: %1;").arg(themePalette().accent.name())
        : QString());
    autoMixStatusLabel_->show();
}

void QueuePanelWidget::refreshTheme() {
    if (lyricsWidget_) lyricsWidget_->applyThemeRefresh();
    update();
}

bool QueuePanelWidget::eventFilter(QObject* watched, QEvent* event) {
    if (queueList_ && (watched == queueList_ || watched == queueList_->viewport())) {
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
            auto* de = static_cast<QDropEvent*>(event);
            if (de->mimeData()->hasFormat("application/x-harmonious-track-keys")
                || de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                de->acceptProposedAction();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto* de = static_cast<QDropEvent*>(event);
            QStringList keys;
            if (de->mimeData()->hasFormat("application/x-harmonious-track-keys")) {
                const QString raw = QString::fromUtf8(de->mimeData()->data("application/x-harmonious-track-keys"));
                keys = raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            } else if (de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                const QString k = QString::fromUtf8(de->mimeData()->data("application/x-harmonious-track-key")).trimmed();
                if (!k.isEmpty()) keys << k;
            }
            if (!keys.isEmpty()) {
                de->acceptProposedAction();
                emit tracksDroppedToQueue(keys);
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace harmonious::ui
