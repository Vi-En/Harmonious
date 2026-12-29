#include "TagEditorDialog.h"
#include "Theme.h"
#include "harmonious/core/AudioFormat.h"

#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <cmath>

namespace harmonious::ui {

namespace {
QLabel* makeSectionLabel(const QString& text) {
    auto* l = new QLabel(text.toUpper());
    l->setObjectName("sectionLabel");
    return l;
}
} // namespace

TagEditorDialog::TagEditorDialog(const TrackRecord& track, QWidget* parent)
    : QDialog(parent), track_(track) {
    setWindowTitle("Tags & Lyrics");
    resize(560, 620);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(22, 20, 22, 18);
    root->setSpacing(14);

    // Header
    auto* title = new QLabel("Tags & Lyrics");
    title->setObjectName("viewTitle");
    root->addWidget(title);

    auto* techCard = new QFrame();
    techCard->setObjectName("rackModule");
    auto* techForm = new QFormLayout(techCard);
    techForm->setContentsMargins(16, 12, 16, 12);
    techForm->setSpacing(6);
    auto* pathLbl = new QLabel(QString::fromStdString(track.path));
    pathLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pathLbl->setWordWrap(true);
    pathLbl->setObjectName("subtle");
    techForm->addRow("File", pathLbl);

    const QString spec = QString("%1 · %2-bit / %3 · %4ch · %5 kbps · %6 MB")
        .arg(QString::fromStdString(track.codec).toUpper())
        .arg(track.bitDepth)
        .arg(QString::fromStdString(formatRateKhz(track.sampleRate)))
        .arg(track.channels)
        .arg(track.bitrateKbps)
        .arg(static_cast<double>(track.fileSize) / (1024.0 * 1024.0), 0, 'f', 2);
    auto* specLbl = new QLabel(spec);
    specLbl->setObjectName("mono");
    techForm->addRow("Format", specLbl);

    const QString lufsStr = track.hasRgTrack
        ? QString("%1 LUFS · Peak %2 dBTP · DR%3")
              .arg(track.integratedLufs, 0, 'f', 1)
              .arg(track.truePeakDbtp, 0, 'f', 1)
              .arg(static_cast<int>(std::round(track.dynamicRangeDb)))
        : QString("Not analyzed");
    auto* lufsLbl = new QLabel(lufsStr);
    lufsLbl->setObjectName("mono");
    techForm->addRow("Loudness", lufsLbl);
    root->addWidget(techCard);

    // Editable metadata
    root->addWidget(makeSectionLabel(track.isCueTrack ? "CUE Metadata (Read-Only)" : "Metadata"));
    auto* form = new QFormLayout();
    form->setSpacing(8);
    titleEdit_ = new QLineEdit(QString::fromStdString(track.title));
    artistEdit_ = new QLineEdit(QString::fromStdString(track.artist));
    albumArtistEdit_ = new QLineEdit(QString::fromStdString(track.albumArtist));
    albumEdit_ = new QLineEdit(QString::fromStdString(track.album));
    composerEdit_ = new QLineEdit(QString::fromStdString(track.composer));
    genreEdit_ = new QLineEdit(QString::fromStdString(track.genre));

    yearSpin_ = new QSpinBox(); yearSpin_->setRange(0, 2100); yearSpin_->setValue(track.year);
    trackSpin_ = new QSpinBox(); trackSpin_->setRange(0, 999); trackSpin_->setValue(track.trackNumber);
    discSpin_ = new QSpinBox(); discSpin_->setRange(0, 99); discSpin_->setValue(track.discNumber);

    auto* numRow = new QHBoxLayout();
    numRow->setSpacing(10);
    numRow->addWidget(new QLabel("Track")); numRow->addWidget(trackSpin_);
    numRow->addWidget(new QLabel("Disc")); numRow->addWidget(discSpin_);
    numRow->addWidget(new QLabel("Year")); numRow->addWidget(yearSpin_);
    numRow->addStretch();

    form->addRow("Title", titleEdit_);
    form->addRow("Artist", artistEdit_);
    form->addRow("Album Artist", albumArtistEdit_);
    form->addRow("Album", albumEdit_);
    form->addRow("Composer", composerEdit_);
    form->addRow("Genre", genreEdit_);
    form->addRow("Index", numRow);
    root->addLayout(form);

    // Embedded lyrics
    root->addWidget(makeSectionLabel("Embedded Lyrics (Supports [mm:ss.xx] LRC)"));
    lyricsEdit_ = new QPlainTextEdit();
    lyricsEdit_->setFont(makeMonoFont(11, false));
    lyricsEdit_->setPlainText(QString::fromStdString(MetadataReader::readEmbeddedLyrics(track.path)));
    lyricsEdit_->document()->setModified(false);
    root->addWidget(lyricsEdit_, 1);

    auto* btns = new QHBoxLayout();
    auto* fetchMetaBtn = new QPushButton("Fetch Tags Online");
    connect(fetchMetaBtn, &QPushButton::clicked, this, [this]() { emit fetchMetadataRequested(track_); });
    auto* fetchLyrBtn = new QPushButton("Fetch Lyrics Online");
    connect(fetchLyrBtn, &QPushButton::clicked, this, [this]() { emit fetchLyricsRequested(track_); });
    btns->addWidget(fetchMetaBtn);
    btns->addWidget(fetchLyrBtn);
    btns->addStretch();
    auto* cancelBtn = new QPushButton("Cancel");
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    auto* saveBtn = new QPushButton("Save Tags");
    saveBtn->setEnabled(!track.isCueTrack);
    connect(saveBtn, &QPushButton::clicked, this, &TagEditorDialog::onSave);
    btns->addWidget(cancelBtn);
    btns->addWidget(saveBtn);
    root->addLayout(btns);

    if (track.isCueTrack) {
        for (auto* w : {titleEdit_, artistEdit_, albumArtistEdit_, albumEdit_, composerEdit_, genreEdit_}) {
            w->setReadOnly(true);
        }
        lyricsEdit_->setReadOnly(true);
    }
}

void TagEditorDialog::onSave() {
    track_.title = titleEdit_->text().toStdString();
    track_.artist = artistEdit_->text().toStdString();
    track_.albumArtist = albumArtistEdit_->text().toStdString();
    track_.album = albumEdit_->text().toStdString();
    track_.composer = composerEdit_->text().toStdString();
    track_.genre = genreEdit_->text().toStdString();
    track_.year = yearSpin_->value();
    track_.trackNumber = trackSpin_->value();
    track_.discNumber = discSpin_->value();

    std::string err;
    const bool updateLyrics = lyricsEdit_->document()->isModified();
    if (!MetadataReader::writeTags(track_, lyricsEdit_->toPlainText().toStdString(), updateLyrics, &err)) {
        QMessageBox::warning(this, "Save Failed", QString::fromStdString(err));
        return;
    }
    accept();
}

bool TagEditorDialog::execBatch(const std::vector<TrackRecord>& tracks,
                                std::vector<TrackRecord>& outUpdated,
                                QWidget* parent) {
    outUpdated.clear();
    if (tracks.empty()) return false;

    QDialog dlg(parent);
    dlg.setWindowTitle(QString("Edit Tags (Batch — %1 Tracks)").arg(tracks.size()));
    dlg.setMinimumWidth(460);
    auto* root = new QVBoxLayout(&dlg);
    root->setContentsMargins(22, 20, 22, 18);
    root->setSpacing(12);

    auto* title = new QLabel(QString("Batch Edit (%1 Tracks)").arg(tracks.size()));
    title->setObjectName("viewTitle");
    root->addWidget(title);

    auto* hint = new QLabel("Leave fields blank to keep each track's existing tag. Set year or disc > 0 to apply.");
    hint->setObjectName("subtle");
    hint->setWordWrap(true);
    root->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(8);
    auto makeEdit = []() {
        auto* e = new QLineEdit();
        e->setPlaceholderText("<Keep existing>");
        return e;
    };
    auto* artistEdit = makeEdit();
    auto* albumArtistEdit = makeEdit();
    auto* albumEdit = makeEdit();
    auto* composerEdit = makeEdit();
    auto* genreEdit = makeEdit();
    auto* yearSpin = new QSpinBox();
    yearSpin->setRange(0, 2100);
    yearSpin->setSpecialValueText("<Keep existing>");
    yearSpin->setValue(0);
    auto* discSpin = new QSpinBox();
    discSpin->setRange(0, 99);
    discSpin->setSpecialValueText("<Keep existing>");
    discSpin->setValue(0);

    form->addRow("Artist", artistEdit);
    form->addRow("Album Artist", albumArtistEdit);
    form->addRow("Album", albumEdit);
    form->addRow("Composer", composerEdit);
    form->addRow("Genre", genreEdit);
    form->addRow("Year", yearSpin);
    form->addRow("Disc", discSpin);
    root->addLayout(form);

    auto* btns = new QHBoxLayout();
    btns->addStretch();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* saveBtn = new QPushButton("Apply to Selected");
    saveBtn->setObjectName("primaryBtn");
    saveBtn->setDefault(true);
    QObject::connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    QObject::connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    btns->addWidget(cancelBtn);
    btns->addWidget(saveBtn);
    root->addLayout(btns);

    if (dlg.exec() != QDialog::Accepted) return false;

    const QString artist = artistEdit->text().trimmed();
    const QString albumArtist = albumArtistEdit->text().trimmed();
    const QString album = albumEdit->text().trimmed();
    const QString composer = composerEdit->text().trimmed();
    const QString genre = genreEdit->text().trimmed();
    const int year = yearSpin->value();
    const int disc = discSpin->value();

    int failures = 0;
    QString lastErr;
    for (TrackRecord tr : tracks) {
        if (tr.isCueTrack) continue;
        bool changed = false;
        if (!artist.isEmpty())      { tr.artist = artist.toStdString(); changed = true; }
        if (!albumArtist.isEmpty()) { tr.albumArtist = albumArtist.toStdString(); changed = true; }
        if (!album.isEmpty())       { tr.album = album.toStdString(); changed = true; }
        if (!composer.isEmpty())    { tr.composer = composer.toStdString(); changed = true; }
        if (!genre.isEmpty())       { tr.genre = genre.toStdString(); changed = true; }
        if (year > 0)               { tr.year = year; changed = true; }
        if (disc > 0)               { tr.discNumber = disc; changed = true; }
        if (!changed) continue;
        std::string err;
        if (!MetadataReader::writeTags(tr, "", false, &err)) {
            ++failures;
            lastErr = QString::fromStdString(err);
            continue;
        }
        outUpdated.push_back(std::move(tr));
    }
    if (failures > 0) {
        QMessageBox::warning(parent, "Batch Tag Warning",
            QString("Failed to update %1 file(s). Last error: %2").arg(failures).arg(lastErr));
    }
    return !outUpdated.empty();
}

} // namespace harmonious::ui
