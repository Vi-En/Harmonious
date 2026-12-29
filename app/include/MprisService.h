#pragma once

#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/library/TrackMetadata.h"

#include <QDBusAbstractAdaptor>
#include <QDBusObjectPath>
#include <QObject>
#include <QVariantMap>

namespace harmonious::ui {

class MprisService : public QObject {
    Q_OBJECT
public:
    explicit MprisService(QObject* parent = nullptr);
    ~MprisService() override;

    bool registerOnBus();
    void updatePlaybackState(PlaybackState st, const TrackRecord& track, double positionSec);

signals:
    void playRequested();
    void pauseRequested();
    void playPauseRequested();
    void stopRequested();
    void nextRequested();
    void prevRequested();
    void seekRequested(double offsetSec);
    void setPositionRequested(double posSec);
    void quitRequested();

private:
    friend class MprisRootAdaptor;
    friend class MprisPlayerAdaptor;

    bool registered_ = false;
    QString playbackStatus_ = "Stopped";
    QVariantMap metadata_;
    qint64 positionUs_ = 0;
};

class MprisRootAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ canQuit)
    Q_PROPERTY(bool CanRaise READ canRaise)
    Q_PROPERTY(bool HasTrackList READ hasTrackList)
    Q_PROPERTY(QString Identity READ identity)
    Q_PROPERTY(QString DesktopEntry READ desktopEntry)
public:
    explicit MprisRootAdaptor(MprisService* svc);
    bool canQuit() const { return true; }
    bool canRaise() const { return true; }
    bool hasTrackList() const { return false; }
    QString identity() const { return "Harmonious"; }
    QString desktopEntry() const { return "harmonious"; }
public slots:
    void Raise() {}
    void Quit();
private:
    MprisService* svc_;
};

class MprisPlayerAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
    Q_PROPERTY(QVariantMap Metadata READ metadata)
    Q_PROPERTY(double Volume READ volume WRITE setVolume)
    Q_PROPERTY(qint64 Position READ position)
    Q_PROPERTY(bool CanGoNext READ canGoNext)
    Q_PROPERTY(bool CanGoPrevious READ canGoPrevious)
    Q_PROPERTY(bool CanPlay READ canPlay)
    Q_PROPERTY(bool CanPause READ canPause)
    Q_PROPERTY(bool CanSeek READ canSeek)
    Q_PROPERTY(bool CanControl READ canControl)
public:
    explicit MprisPlayerAdaptor(MprisService* svc);
    QString playbackStatus() const;
    QVariantMap metadata() const;
    double volume() const { return 1.0; }
    void setVolume(double) {}
    qint64 position() const;
    bool canGoNext() const { return true; }
    bool canGoPrevious() const { return true; }
    bool canPlay() const { return true; }
    bool canPause() const { return true; }
    bool canSeek() const { return true; }
    bool canControl() const { return true; }
public slots:
    void Play();
    void Pause();
    void PlayPause();
    void Stop();
    void Next();
    void Previous();
    void Seek(qint64 offsetUs);
    void SetPosition(const QDBusObjectPath& trackId, qint64 positionUs);
private:
    MprisService* svc_;
};

} // namespace harmonious::ui
