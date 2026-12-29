#include "MprisService.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QStringList>
#include <QUrl>

#include <algorithm>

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

void MprisService::emitSeeked(double positionSec) {
    positionUs_ = static_cast<qint64>(std::max(0.0, positionSec) * 1000000.0);
    if (!registered_) return;
    QDBusMessage msg = QDBusMessage::createSignal(
        "/org/mpris/MediaPlayer2",
        "org.mpris.MediaPlayer2.Player",
        "Seeked");
    msg << positionUs_;
    QDBusConnection::sessionBus().send(msg);
}

void MprisService::updatePlaybackState(PlaybackState st, const TrackRecord& track, double positionSec,
                                       const QString& artUrl, int repeatMode, bool shuffle,
                                       double volumeLinear) {
    playbackStatus_ = (st == PlaybackState::Playing) ? "Playing"
                    : (st == PlaybackState::Paused)  ? "Paused"
                                                     : "Stopped";
    loopStatus_ = (repeatMode == 2) ? "Track" : (repeatMode == 1) ? "Playlist" : "None";
    shuffle_ = shuffle;
    volume_ = std::clamp(volumeLinear, 0.0, 1.0);
    positionUs_ = static_cast<qint64>(std::max(0.0, positionSec) * 1000000.0);

    QVariantMap m;
    if (!track.path.empty()) {
        m["mpris:trackid"] = QVariant::fromValue(QDBusObjectPath("/org/mpris/MediaPlayer2/Track/1"));
        m["xesam:title"] = QString::fromStdString(track.displayTitle());
        m["xesam:artist"] = QStringList{QString::fromStdString(track.displayArtist())};
        m["xesam:album"] = QString::fromStdString(track.displayAlbum());
        m["xesam:url"] = QUrl::fromLocalFile(QString::fromStdString(track.path)).toString();
        m["mpris:length"] = static_cast<qint64>(track.durationSec * 1000000.0);
        if (!artUrl.isEmpty()) m["mpris:artUrl"] = artUrl;
    }
    metadata_ = m;

    if (!registered_) return;
    QVariantMap changed;
    changed["PlaybackStatus"] = playbackStatus_;
    changed["LoopStatus"] = loopStatus_;
    changed["Shuffle"] = shuffle_;
    changed["Volume"] = volume_;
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

void MprisRootAdaptor::Raise() { emit svc_->raiseRequested(); }
void MprisRootAdaptor::Quit() { emit svc_->quitRequested(); }

MprisPlayerAdaptor::MprisPlayerAdaptor(MprisService* svc)
    : QDBusAbstractAdaptor(svc), svc_(svc) {}

QString MprisPlayerAdaptor::playbackStatus() const { return svc_->playbackStatus_; }
QString MprisPlayerAdaptor::loopStatus() const { return svc_->loopStatus_; }
void MprisPlayerAdaptor::setLoopStatus(const QString& status) {
    int mode = 0;
    if (status == "Track") mode = 2;
    else if (status == "Playlist") mode = 1;
    emit svc_->loopStatusSetRequested(mode);
}
bool MprisPlayerAdaptor::shuffle() const { return svc_->shuffle_; }
void MprisPlayerAdaptor::setShuffle(bool on) { emit svc_->shuffleSetRequested(on); }
QVariantMap MprisPlayerAdaptor::metadata() const { return svc_->metadata_; }
double MprisPlayerAdaptor::volume() const { return svc_->volume_; }
void MprisPlayerAdaptor::setVolume(double v) { emit svc_->volumeSetRequested(std::clamp(v, 0.0, 1.0)); }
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
