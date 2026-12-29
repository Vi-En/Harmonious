#include "MprisService.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QStringList>
#include <QUrl>

namespace harmonious::ui {

MprisService::MprisService(QObject* parent)
    : QObject(parent) {
    new MprisRootAdaptor(this);
    new MprisPlayerAdaptor(this);
}

MprisService::~MprisService() {
    if (registered_) {
        auto bus = QDBusConnection::sessionBus();
        bus.unregisterObject("/org/mpris/MediaPlayer2");
        bus.unregisterService("org.mpris.MediaPlayer2.harmonious");
    }
}

bool MprisService::registerOnBus() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return false;
    if (!bus.registerService("org.mpris.MediaPlayer2.harmonious")) return false;
    if (!bus.registerObject("/org/mpris/MediaPlayer2", this)) return false;
    registered_ = true;
    return true;
}

void MprisService::updatePlaybackState(PlaybackState st, const TrackRecord& track, double positionSec) {
    playbackStatus_ = (st == PlaybackState::Playing) ? "Playing"
                    : (st == PlaybackState::Paused)  ? "Paused"
                                                     : "Stopped";
    positionUs_ = static_cast<qint64>(positionSec * 1000000.0);

    QVariantMap m;
    if (!track.path.empty()) {
        m["mpris:trackid"] = QVariant::fromValue(QDBusObjectPath("/org/mpris/MediaPlayer2/Track/1"));
        m["xesam:title"] = QString::fromStdString(track.displayTitle());
        m["xesam:artist"] = QStringList{QString::fromStdString(track.displayArtist())};
        m["xesam:album"] = QString::fromStdString(track.displayAlbum());
        m["xesam:url"] = QUrl::fromLocalFile(QString::fromStdString(track.path)).toString();
        m["mpris:length"] = static_cast<qint64>(track.durationSec * 1000000.0);
    }
    metadata_ = m;

    if (!registered_) return;
    QVariantMap changed;
    changed["PlaybackStatus"] = playbackStatus_;
    changed["Metadata"] = metadata_;
    QDBusMessage msg = QDBusMessage::createSignal(
        "/org/mpris/MediaPlayer2",
        "org.freedesktop.DBus.Properties",
        "PropertiesChanged");
    msg << "org.mpris.MediaPlayer2.Player" << changed << QStringList{};
    QDBusConnection::sessionBus().send(msg);
}

MprisRootAdaptor::MprisRootAdaptor(MprisService* svc)
    : QDBusAbstractAdaptor(svc), svc_(svc) {}

void MprisRootAdaptor::Quit() {
    emit svc_->quitRequested();
}

MprisPlayerAdaptor::MprisPlayerAdaptor(MprisService* svc)
    : QDBusAbstractAdaptor(svc), svc_(svc) {}

QString MprisPlayerAdaptor::playbackStatus() const { return svc_->playbackStatus_; }
QVariantMap MprisPlayerAdaptor::metadata() const { return svc_->metadata_; }
qint64 MprisPlayerAdaptor::position() const { return svc_->positionUs_; }

void MprisPlayerAdaptor::Play() { emit svc_->playRequested(); }
void MprisPlayerAdaptor::Pause() { emit svc_->pauseRequested(); }
void MprisPlayerAdaptor::PlayPause() { emit svc_->playPauseRequested(); }
void MprisPlayerAdaptor::Stop() { emit svc_->stopRequested(); }
void MprisPlayerAdaptor::Next() { emit svc_->nextRequested(); }
void MprisPlayerAdaptor::Previous() { emit svc_->prevRequested(); }
void MprisPlayerAdaptor::Seek(qint64 offsetUs) { emit svc_->seekRequested(static_cast<double>(offsetUs) / 1000000.0); }
void MprisPlayerAdaptor::SetPosition(const QDBusObjectPath&, qint64 positionUs) {
    emit svc_->setPositionRequested(static_cast<double>(positionUs) / 1000000.0);
}

} // namespace harmonious::ui
