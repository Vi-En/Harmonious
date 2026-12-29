#include "SettingsStore.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace harmonious::ui {

namespace {

QJsonObject dspToJson(const DspConfig& d) {
    QJsonObject o;
    o["bitPerfectMode"] = d.bitPerfectMode;
    o["preampDb"] = d.preampDb;
    o["volumeDb"] = d.volumeDb;
    o["mute"] = d.mute;
    o["balance"] = d.balance;
    o["monoMix"] = d.monoMix;
    o["swapChannels"] = d.swapChannels;
    o["invertPhaseL"] = d.invertPhaseL;
    o["invertPhaseR"] = d.invertPhaseR;
    o["crossfadeSec"] = d.crossfadeSec;

    QJsonObject conv;
    conv["enabled"] = d.convolver.enabled;
    conv["irPath"] = QString::fromStdString(d.convolver.irPath);
    conv["wetPercent"] = d.convolver.wetPercent;
    conv["preampDb"] = d.convolver.preampDb;
    conv["normalizeIr"] = d.convolver.normalizeIr;
    o["convolver"] = conv;

    QJsonObject tp;
    tp["enabled"] = d.timePitch.enabled;
    tp["tempoRatio"] = d.timePitch.tempoRatio;
    tp["pitchSemitones"] = d.timePitch.pitchSemitones;
    tp["preserveFormants"] = d.timePitch.preserveFormants;
    tp["highQualityR3"] = d.timePitch.highQualityR3;
    o["timePitch"] = tp;

    QJsonObject filt;
    filt["subsonicEnabled"] = d.filters.subsonicEnabled;
    filt["subsonicHz"] = d.filters.subsonicHz;
    filt["ultrasonicEnabled"] = d.filters.ultrasonicEnabled;
    filt["ultrasonicHz"] = d.filters.ultrasonicHz;
    o["filters"] = filt;

    QJsonObject eq;
    eq["enabled"] = d.eq.enabled;
    eq["graphicMode"] = d.eq.graphicMode;
    eq["preampDb"] = d.eq.preampDb;
    QJsonArray gArr;
    for (double g : d.eq.graphicGainsDb) gArr.append(g);
    eq["graphicGainsDb"] = gArr;
    QJsonArray bands;
    for (const auto& b : d.eq.bands) {
        QJsonObject bo;
        bo["enabled"] = b.enabled;
        bo["type"] = static_cast<int>(b.type);
        bo["freqHz"] = b.freqHz;
        bo["gainDb"] = b.gainDb;
        bo["q"] = b.q;
        bo["channel"] = static_cast<int>(b.channel);
        bands.append(bo);
    }
    eq["bands"] = bands;
    o["eq"] = eq;

    QJsonObject ambi;
    ambi["enabled"] = d.ambiophonics.enabled;
    ambi["attenuationDb"] = d.ambiophonics.attenuationDb;
    ambi["delayUs"] = d.ambiophonics.delayUs;
    ambi["lpfCutoffHz"] = d.ambiophonics.lpfCutoffHz;
    o["ambiophonics"] = ambi;

    QJsonObject del;
    del["enabled"] = d.channelDelay.enabled;
    del["leftMs"] = d.channelDelay.leftMs;
    del["rightMs"] = d.channelDelay.rightMs;
    o["channelDelay"] = del;

    QJsonObject al;
    al["enabled"] = d.adaptiveLoudness.enabled;
    al["strength"] = d.adaptiveLoudness.strength;
    al["referenceDb"] = d.adaptiveLoudness.referenceDb;
    o["adaptiveLoudness"] = al;

    QJsonObject agc;
    agc["enabled"] = d.agc.enabled;
    agc["targetDb"] = d.agc.targetDb;
    agc["maxBoostDb"] = d.agc.maxBoostDb;
    agc["maxCutDb"] = d.agc.maxCutDb;
    agc["gateDb"] = d.agc.gateDb;
    agc["attackMs"] = d.agc.attackMs;
    agc["releaseMs"] = d.agc.releaseMs;
    o["agc"] = agc;

    QJsonObject dsd;
    dsd["mode"] = static_cast<int>(d.dsdOutput.mode);
    dsd["gainDb"] = d.dsdOutput.gainDb;
    o["dsdOutput"] = dsd;

    QJsonObject sk;
    sk["enabled"] = d.skipSilence.enabled;
    sk["thresholdDb"] = d.skipSilence.thresholdDb;
    sk["minDurationMs"] = d.skipSilence.minDurationMs;
    o["skipSilence"] = sk;

    QJsonObject rs;
    rs["mode"] = static_cast<int>(d.resampler.mode);
    rs["fixedTargetRate"] = static_cast<int>(d.resampler.fixedTargetRate);
    rs["quality"] = static_cast<int>(d.resampler.quality);
    rs["phase"] = static_cast<int>(d.resampler.phase);
    rs["passbandPercent"] = d.resampler.passbandPercent;
    rs["allowAliasing"] = d.resampler.allowAliasing;
    o["resampler"] = rs;

    QJsonObject cf;
    cf["enabled"] = d.crossfeed.enabled;
    cf["preset"] = static_cast<int>(d.crossfeed.preset);
    cf["cutoffHz"] = d.crossfeed.cutoffHz;
    cf["feedDb"] = d.crossfeed.feedDb;
    o["crossfeed"] = cf;

    QJsonObject rg;
    rg["mode"] = static_cast<int>(d.replayGain.mode);
    rg["preampWithRgDb"] = d.replayGain.preampWithRgDb;
    rg["preampWithoutRgDb"] = d.replayGain.preampWithoutRgDb;
    rg["preventClipping"] = d.replayGain.preventClipping;
    rg["targetLufs"] = d.replayGain.targetLufs;
    o["replayGain"] = rg;

    QJsonObject dyn;
    dyn["compEnabled"] = d.dynamics.compEnabled;
    dyn["thresholdDb"] = d.dynamics.thresholdDb;
    dyn["ratio"] = d.dynamics.ratio;
    dyn["attackMs"] = d.dynamics.attackMs;
    dyn["releaseMs"] = d.dynamics.releaseMs;
    dyn["kneeDb"] = d.dynamics.kneeDb;
    dyn["makeupDb"] = d.dynamics.makeupDb;
    dyn["limiterEnabled"] = d.dynamics.limiterEnabled;
    dyn["ceilingDb"] = d.dynamics.ceilingDb;
    dyn["lookaheadMs"] = d.dynamics.lookaheadMs;
    dyn["limiterReleaseMs"] = d.dynamics.limiterReleaseMs;
    dyn["softClip"] = d.dynamics.softClip;
    o["dynamics"] = dyn;

    QJsonObject dith;
    dith["mode"] = static_cast<int>(d.dither.mode);
    dith["targetBits"] = static_cast<int>(d.dither.targetBits);
    o["dither"] = dith;
    return o;
}

DspConfig dspFromJson(const QJsonObject& o) {
    DspConfig d;
    d.bitPerfectMode = o["bitPerfectMode"].toBool(d.bitPerfectMode);
    d.preampDb = o["preampDb"].toDouble(d.preampDb);
    d.volumeDb = o["volumeDb"].toDouble(d.volumeDb);
    d.mute = o["mute"].toBool(d.mute);
    d.balance = o["balance"].toDouble(d.balance);
    d.monoMix = o["monoMix"].toBool(d.monoMix);
    d.swapChannels = o["swapChannels"].toBool(d.swapChannels);
    d.invertPhaseL = o["invertPhaseL"].toBool(d.invertPhaseL);
    d.invertPhaseR = o["invertPhaseR"].toBool(d.invertPhaseR);
    d.crossfadeSec = o["crossfadeSec"].toDouble(0.0);

    if (auto conv = o["convolver"].toObject(); !conv.isEmpty()) {
        d.convolver.enabled = conv["enabled"].toBool(false);
        d.convolver.irPath = conv["irPath"].toString().toStdString();
        d.convolver.wetPercent = conv["wetPercent"].toDouble(100.0);
        d.convolver.preampDb = conv["preampDb"].toDouble(0.0);
        d.convolver.normalizeIr = conv["normalizeIr"].toBool(true);
    }

    if (auto tp = o["timePitch"].toObject(); !tp.isEmpty()) {
        d.timePitch.enabled = tp["enabled"].toBool(false);
        d.timePitch.tempoRatio = tp["tempoRatio"].toDouble(1.0);
        d.timePitch.pitchSemitones = tp["pitchSemitones"].toDouble(0.0);
        d.timePitch.preserveFormants = tp["preserveFormants"].toBool(true);
        d.timePitch.highQualityR3 = tp["highQualityR3"].toBool(true);
    }

    if (auto filt = o["filters"].toObject(); !filt.isEmpty()) {
        d.filters.subsonicEnabled = filt["subsonicEnabled"].toBool(false);
        d.filters.subsonicHz = filt["subsonicHz"].toDouble(20.0);
        d.filters.ultrasonicEnabled = filt["ultrasonicEnabled"].toBool(false);
        d.filters.ultrasonicHz = filt["ultrasonicHz"].toDouble(22000.0);
    }

    if (auto eq = o["eq"].toObject(); !eq.isEmpty()) {
        d.eq.enabled = eq["enabled"].toBool(false);
        d.eq.graphicMode = eq["graphicMode"].toBool(false);
        d.eq.preampDb = eq["preampDb"].toDouble(0.0);
        const auto gArr = eq["graphicGainsDb"].toArray();
        for (int i = 0; i < gArr.size() && i < static_cast<int>(kGraphicEqBands); ++i) {
            d.eq.graphicGainsDb[i] = gArr[i].toDouble(0.0);
        }
        for (const auto& v : eq["bands"].toArray()) {
            auto bo = v.toObject();
            EqBandConfig b;
            b.enabled = bo["enabled"].toBool(true);
            b.type = static_cast<FilterType>(bo["type"].toInt(0));
            b.freqHz = bo["freqHz"].toDouble(1000.0);
            b.gainDb = bo["gainDb"].toDouble(0.0);
            b.q = bo["q"].toDouble(1.41);
            b.channel = static_cast<EqChannel>(bo["channel"].toInt(0));
            if (d.eq.bands.size() < kMaxEqBands) d.eq.bands.push_back(b);
        }
    }

    if (auto ambi = o["ambiophonics"].toObject(); !ambi.isEmpty()) {
        d.ambiophonics.enabled = ambi["enabled"].toBool(false);
        d.ambiophonics.attenuationDb = ambi["attenuationDb"].toDouble(3.0);
        d.ambiophonics.delayUs = ambi["delayUs"].toDouble(70.0);
        d.ambiophonics.lpfCutoffHz = ambi["lpfCutoffHz"].toDouble(5000.0);
    }
    if (auto del = o["channelDelay"].toObject(); !del.isEmpty()) {
        d.channelDelay.enabled = del["enabled"].toBool(false);
        d.channelDelay.leftMs = del["leftMs"].toDouble(0.0);
        d.channelDelay.rightMs = del["rightMs"].toDouble(0.0);
    }
    if (auto al = o["adaptiveLoudness"].toObject(); !al.isEmpty()) {
        d.adaptiveLoudness.enabled = al["enabled"].toBool(false);
        d.adaptiveLoudness.strength = al["strength"].toDouble(0.7);
        d.adaptiveLoudness.referenceDb = al["referenceDb"].toDouble(0.0);
    }
    if (auto agc = o["agc"].toObject(); !agc.isEmpty()) {
        d.agc.enabled = agc["enabled"].toBool(false);
        d.agc.targetDb = agc["targetDb"].toDouble(-14.0);
        d.agc.maxBoostDb = agc["maxBoostDb"].toDouble(12.0);
        d.agc.maxCutDb = agc["maxCutDb"].toDouble(12.0);
        d.agc.gateDb = agc["gateDb"].toDouble(-55.0);
        d.agc.attackMs = agc["attackMs"].toDouble(50.0);
        d.agc.releaseMs = agc["releaseMs"].toDouble(400.0);
    }
    if (auto dsd = o["dsdOutput"].toObject(); !dsd.isEmpty()) {
        d.dsdOutput.mode = static_cast<DsdOutputMode>(dsd["mode"].toInt(0));
        d.dsdOutput.gainDb = dsd["gainDb"].toDouble(-6.0);
    }
    if (auto sk = o["skipSilence"].toObject(); !sk.isEmpty()) {
        d.skipSilence.enabled = sk["enabled"].toBool(false);
        d.skipSilence.thresholdDb = sk["thresholdDb"].toDouble(-55.0);
        d.skipSilence.minDurationMs = sk["minDurationMs"].toDouble(400.0);
    }

    if (auto rs = o["resampler"].toObject(); !rs.isEmpty()) {
        d.resampler.mode = static_cast<ResamplerMode>(rs["mode"].toInt(0));
        d.resampler.fixedTargetRate = static_cast<uint32_t>(rs["fixedTargetRate"].toInt(96000));
        d.resampler.quality = static_cast<ResamplerQuality>(rs["quality"].toInt(1));
        d.resampler.phase = static_cast<ResamplerPhase>(rs["phase"].toInt(0));
        d.resampler.passbandPercent = rs["passbandPercent"].toDouble(95.0);
        d.resampler.allowAliasing = rs["allowAliasing"].toBool(false);
    }

    if (auto cf = o["crossfeed"].toObject(); !cf.isEmpty()) {
        d.crossfeed.enabled = cf["enabled"].toBool(false);
        d.crossfeed.preset = static_cast<CrossfeedPreset>(cf["preset"].toInt(0));
        d.crossfeed.cutoffHz = cf["cutoffHz"].toDouble(700.0);
        d.crossfeed.feedDb = cf["feedDb"].toDouble(4.5);
    }

    if (auto rg = o["replayGain"].toObject(); !rg.isEmpty()) {
        d.replayGain.mode = static_cast<ReplayGainMode>(rg["mode"].toInt(0));
        d.replayGain.preampWithRgDb = rg["preampWithRgDb"].toDouble(0.0);
        d.replayGain.preampWithoutRgDb = rg["preampWithoutRgDb"].toDouble(-4.0);
        d.replayGain.preventClipping = rg["preventClipping"].toBool(true);
        d.replayGain.targetLufs = rg["targetLufs"].toDouble(-18.0);
    }

    if (auto dyn = o["dynamics"].toObject(); !dyn.isEmpty()) {
        d.dynamics.compEnabled = dyn["compEnabled"].toBool(false);
        d.dynamics.thresholdDb = dyn["thresholdDb"].toDouble(-18.0);
        d.dynamics.ratio = dyn["ratio"].toDouble(3.0);
        d.dynamics.attackMs = dyn["attackMs"].toDouble(10.0);
        d.dynamics.releaseMs = dyn["releaseMs"].toDouble(120.0);
        d.dynamics.kneeDb = dyn["kneeDb"].toDouble(6.0);
        d.dynamics.makeupDb = dyn["makeupDb"].toDouble(0.0);
        d.dynamics.limiterEnabled = dyn["limiterEnabled"].toBool(true);
        d.dynamics.ceilingDb = dyn["ceilingDb"].toDouble(-0.3);
        d.dynamics.lookaheadMs = dyn["lookaheadMs"].toDouble(3.0);
        d.dynamics.limiterReleaseMs = dyn["limiterReleaseMs"].toDouble(60.0);
        d.dynamics.softClip = dyn["softClip"].toBool(false);
    }

    if (auto dith = o["dither"].toObject(); !dith.isEmpty()) {
        d.dither.mode = static_cast<DitherMode>(dith["mode"].toInt(2));
        d.dither.targetBits = static_cast<uint32_t>(dith["targetBits"].toInt(0));
    }

    return d;
}

} // namespace

QString SettingsStore::defaultConfigPath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/harmonious";
    return dir + "/settings.json";
}

QString SettingsStore::defaultDataDir() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/harmonious";
}

QString SettingsStore::defaultDatabasePath() {
    return defaultDataDir() + "/library.db";
}

QString SettingsStore::modulesRootDir() {
    return defaultDataDir() + "/modules";
}

QString SettingsStore::stemCacheDir() {
    return defaultDataDir() + "/stems";
}

void SettingsStore::migrateLegacyDataIfNeeded() {
    const QString cfgLoc = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    const QString dataLoc = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);

    const QString dstCfg = defaultConfigPath();
    if (!QFileInfo::exists(dstCfg)) {
        const QString legacyCfg = cfgLoc + "/aether-audio/settings.json";
        if (QFileInfo::exists(legacyCfg)) {
            QDir().mkpath(QFileInfo(dstCfg).absolutePath());
            QFile::copy(legacyCfg, dstCfg);
        }
    }

    const QString dstDb = defaultDatabasePath();
    if (!QFileInfo::exists(dstDb)) {
        const QStringList legacyDbs = {
            dataLoc + "/C-Harmonious/C/Harmonious/library.db",
            dataLoc + "/AetherAudio/AetherAudio/library.db",
            dataLoc + "/aether-audio/library.db"
        };
        for (const QString& src : legacyDbs) {
            if (QFileInfo::exists(src)) {
                QDir().mkpath(QFileInfo(dstDb).absolutePath());
                QFile::copy(src, dstDb);
                for (const char* suf : {"-wal", "-shm"}) {
                    if (QFileInfo::exists(src + suf)) {
                        QFile::copy(src + suf, dstDb + suf);
                    }
                }
                break;
            }
        }
    }
}

QString SettingsStore::dspToJsonString(const DspConfig& dsp) {
    return QString::fromUtf8(QJsonDocument(dspToJson(dsp)).toJson(QJsonDocument::Compact));
}

bool SettingsStore::dspFromJsonString(const QString& json, DspConfig& out) {
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;
    out = dspFromJson(doc.object());
    return true;
}

AppSettings SettingsStore::load(const QString& path) {
    AppSettings s;
    // Provide clean starter EQ bands (bypassed until enabled)
    s.dsp.eq.bands = {
        {true, FilterType::LowShelf,  80.0,   0.0, 0.707},
        {true, FilterType::Peaking,   250.0,  0.0, 1.0},
        {true, FilterType::Peaking,   1000.0, 0.0, 1.0},
        {true, FilterType::Peaking,   4000.0, 0.0, 1.4},
        {true, FilterType::HighShelf, 10000.0,0.0, 0.707},
    };

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return s;
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return s;

    const auto root = doc.object();
    if (root.contains("dsp")) s.dsp = dspFromJson(root["dsp"].toObject());
    s.outputBackend = root["outputBackend"].toString(s.outputBackend);
    s.outputDevice = root["outputDevice"].toString(s.outputDevice);
    s.bufferMs = static_cast<uint32_t>(root["bufferMs"].toInt(static_cast<int>(s.bufferMs)));
    s.shuffle = root["shuffle"].toBool(s.shuffle);
    s.repeatMode = root["repeatMode"].toInt(s.repeatMode);
    s.windowGeometry = QByteArray::fromBase64(root["windowGeometry"].toString().toLatin1());
    s.lastViewIndex = root["lastViewIndex"].toInt(0);
    s.lastQueueKeys.clear();
    for (const auto& v : root["lastQueueKeys"].toArray()) {
        s.lastQueueKeys.append(v.toString());
    }
    s.lastQueueIndex = root["lastQueueIndex"].toInt(-1);
    s.lastPositionSec = root["lastPositionSec"].toDouble(0.0);
    s.themeMode = root["themeMode"].toInt(0);
    s.modulesRepo = root["modulesRepo"].toString(s.modulesRepo);
    s.stemCacheLimitGb = qBound(1, root["stemCacheLimitGb"].toInt(s.stemCacheLimitGb), 32);
    s.useDiscreteGpu = root["useDiscreteGpu"].toBool(false);
    s.remixShifts = qBound(0, root["remixShifts"].toInt(0), 2);
    s.closeToTray = root["closeToTray"].toBool(false);
    s.autoMixEnabled = root["autoMixEnabled"].toBool(false);
    s.autoMixStyle = qBound(0, root["autoMixStyle"].toInt(0), 3);
    s.autoMixDurationSec = qBound(6.0, root["autoMixDurationSec"].toDouble(10.0), 16.0);
    s.autoMixKeyMatch = root["autoMixKeyMatch"].toBool(true);
    s.autoMixUseStems = root["autoMixUseStems"].toBool(true);
    s.devicePresetMap.clear();
    if (auto dm = root["devicePresetMap"].toObject(); !dm.isEmpty()) {
        for (auto it = dm.begin(); it != dm.end(); ++it) {
            const QString preset = it.value().toString();
            if (!preset.isEmpty()) s.devicePresetMap.insert(it.key(), preset);
        }
    }
    return s;
}

bool SettingsStore::save(const AppSettings& s, const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonObject root;
    root["dsp"] = dspToJson(s.dsp);
    root["outputBackend"] = s.outputBackend;
    root["outputDevice"] = s.outputDevice;
    root["bufferMs"] = static_cast<int>(s.bufferMs);
    root["shuffle"] = s.shuffle;
    root["repeatMode"] = s.repeatMode;
    root["windowGeometry"] = QString::fromLatin1(s.windowGeometry.toBase64());
    root["lastViewIndex"] = s.lastViewIndex;
    QJsonArray qarr;
    for (const auto& k : s.lastQueueKeys) qarr.append(k);
    root["lastQueueKeys"] = qarr;
    root["lastQueueIndex"] = s.lastQueueIndex;
    root["lastPositionSec"] = s.lastPositionSec;
    root["themeMode"] = s.themeMode;
    root["modulesRepo"] = s.modulesRepo;
    root["stemCacheLimitGb"] = s.stemCacheLimitGb;
    root["useDiscreteGpu"] = s.useDiscreteGpu;
    root["remixShifts"] = qBound(0, s.remixShifts, 2);
    root["closeToTray"] = s.closeToTray;
    root["autoMixEnabled"] = s.autoMixEnabled;
    root["autoMixStyle"] = qBound(0, s.autoMixStyle, 3);
    root["autoMixDurationSec"] = qBound(6.0, s.autoMixDurationSec, 16.0);
    root["autoMixKeyMatch"] = s.autoMixKeyMatch;
    root["autoMixUseStems"] = s.autoMixUseStems;
    QJsonObject dm;
    for (auto it = s.devicePresetMap.constBegin(); it != s.devicePresetMap.constEnd(); ++it) {
        if (!it.value().isEmpty()) dm[it.key()] = it.value();
    }
    root["devicePresetMap"] = dm;

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

} // namespace harmonious::ui
