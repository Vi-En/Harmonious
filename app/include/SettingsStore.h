#pragma once

#include "harmonious/dsp/DspConfig.h"

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>

namespace harmonious::ui {

struct AppSettings {
    DspConfig dsp;
    QString outputBackend = "PipeWire";
    QString outputDevice = "default";
    uint32_t bufferMs = 100;
    bool shuffle = false;
    int repeatMode = 0; // 0=Off, 1=All, 2=One
    QByteArray windowGeometry;
    int lastViewIndex = 0;
    // Session resume for local collection
    QStringList lastQueueKeys;
    int lastQueueIndex = -1;
    double lastPositionSec = 0.0;
    int themeMode = 0; // 0=ObsidianStudio (Dark), 1=BraunCeramic (Light)
    QString modulesRepo = QStringLiteral("Vi-En/Harmonious");
    int stemCacheLimitGb = 4;
    bool useDiscreteGpu = false;
    int remixShifts = 0;
    bool closeToTray = false;
    // Playlist Stem Auto-Mix preferences
    bool autoMixEnabled = false;
    int autoMixStyle = 0; // 0=VocalOverInst, 1=BassSwap, 2=SmoothBlend, 3=BeatFade
    double autoMixDurationSec = 10.0;
    bool autoMixKeyMatch = true;
    bool autoMixUseStems = true;
    // Per-output-device auto-switching DSP preset binding (deviceId -> presetName)
    QMap<QString, QString> devicePresetMap;
};

class SettingsStore {
public:
    static QString defaultConfigPath();
    static QString defaultDataDir();
    static QString defaultDatabasePath();
    static QString modulesRootDir();
    static QString stemCacheDir();
    static void migrateLegacyDataIfNeeded();
    static AppSettings load(const QString& path = defaultConfigPath());
    static bool save(const AppSettings& settings, const QString& path = defaultConfigPath());

    static QString dspToJsonString(const DspConfig& dsp);
    static bool dspFromJsonString(const QString& json, DspConfig& out);
};

} // namespace harmonious::ui
