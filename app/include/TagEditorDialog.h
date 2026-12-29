#pragma once

#include "harmonious/library/TrackMetadata.h"

#include <QDialog>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <vector>

namespace harmonious::ui {

class TagEditorDialog : public QDialog {
    Q_OBJECT
public:
    explicit TagEditorDialog(const TrackRecord& track, QWidget* parent = nullptr);

    static bool execBatch(const std::vector<TrackRecord>& tracks,
                          std::vector<TrackRecord>& outUpdated,
                          QWidget* parent = nullptr);

    const TrackRecord& updatedTrack() const { return track_; }
    QString updatedLyrics() const { return lyricsEdit_->toPlainText(); }
    bool lyricsModified() const { return lyricsEdit_->document()->isModified(); }

signals:
    void fetchMetadataRequested(const harmonious::TrackRecord& track);
    void fetchLyricsRequested(const harmonious::TrackRecord& track);

private:
    void onSave();

    TrackRecord track_;
    QLineEdit* titleEdit_ = nullptr;
    QLineEdit* artistEdit_ = nullptr;
    QLineEdit* albumArtistEdit_ = nullptr;
    QLineEdit* albumEdit_ = nullptr;
    QLineEdit* composerEdit_ = nullptr;
    QLineEdit* genreEdit_ = nullptr;
    QSpinBox* yearSpin_ = nullptr;
    QSpinBox* trackSpin_ = nullptr;
    QSpinBox* discSpin_ = nullptr;
    QPlainTextEdit* lyricsEdit_ = nullptr;
};

} // namespace harmonious::ui
