#include "ModuleManager.h"
#include "SettingsStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

namespace harmonious::ui {

namespace {
constexpr const char* kModuleUserAgent = "Harmonious/3.0 (Module Manager)";

QString readJsonVersion(const QString& jsonPath) {
    QFile f(jsonPath);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const auto doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return {};
    return doc.object()["version"].toString();
}

QString readJsonId(const QString& jsonPath) {
    QFile f(jsonPath);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const auto doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return {};
    return doc.object()["id"].toString();
}
} // namespace

ModuleManager::ModuleManager(QObject* parent)
    : QObject(parent), nam_(new QNetworkAccessManager(this)),
      inactivityTimer_(new QTimer(this)), catalog_(defaultCatalog()) {
    inactivityTimer_->setSingleShot(true);
    inactivityTimer_->setInterval(60000); // 60 s inactivity timeout (safe for 185-500 MB ONNX downloads!)
    connect(inactivityTimer_, &QTimer::timeout, this, [this]() {
        if (activeDownload_) {
            activeDownload_->abort();
        }
    });
}

QString ModuleManager::modulesRoot() {
    return SettingsStore::modulesRootDir();
}

QString ModuleManager::moduleDir(const QString& id) {
    return modulesRoot() + "/" + id;
}

std::vector<ModuleDescriptor> ModuleManager::defaultCatalog() {
    return {
        {
            QStringLiteral("soulseek"),
            QStringLiteral("Soulseek (Headless Nicotine+)"),
            QStringLiteral("1.0.0"),
            QStringLiteral("GPL-3.0-or-later"),
            QStringLiteral("Search, downloads, uploads, shared folders, wishlists, and user browsing via embedded headless pynicotine."),
            {},
            {},
            5 * 1024 * 1024
        },
        {
            QStringLiteral("remix"),
            QStringLiteral("Remix Studio (4-Stem ONNX)"),
            QStringLiteral("1.0.0"),
            QStringLiteral("MIT"),
            QStringLiteral("Native ONNX Runtime + htdemucs 4-stem separation (Vocals, Drums, Bass, Other) with lossless FLAC caching."),
            {},
            {},
            110LL * 1024 * 1024
        }
    };
}

bool ModuleManager::parseManifestJson(const QByteArray& json, std::vector<ModuleDescriptor>& out, QString* error) {
    QJsonParseError pe{};
    const auto doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QString("Invalid manifest JSON: %1").arg(pe.errorString());
        return false;
    }
    const auto arr = doc.object()["modules"].toArray();
    if (arr.isEmpty()) {
        if (error) *error = QStringLiteral("Manifest contains no module entries.");
        return false;
    }
    std::vector<ModuleDescriptor> parsed;
    for (const auto& v : arr) {
        if (!v.isObject()) continue;
        const auto o = v.toObject();
        ModuleDescriptor d;
        d.id = o["id"].toString().trimmed();
        d.name = o["name"].toString(d.id);
        d.version = o["version"].toString("1.0.0");
        d.license = o["license"].toString();
        d.description = o["description"].toString();
        d.downloadUrl = o["url"].toString();
        d.sha256 = o["sha256"].toString().trimmed().toLower();
        d.sizeBytes = static_cast<int64_t>(o["size_bytes"].toDouble(0));
        if (!d.id.isEmpty()) parsed.push_back(std::move(d));
    }
    if (parsed.empty()) {
        if (error) *error = QStringLiteral("Manifest contained no valid module descriptors.");
        return false;
    }
    out = std::move(parsed);
    return true;
}

QString ModuleManager::fileSha256Hex(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) return {};
    return QString::fromLatin1(h.result().toHex()).toLower();
}

bool ModuleManager::verifyArchivePathsSafe(const QString& tarPath, QString* error) {
    QProcess proc;
    proc.start("tar", {"-tzf", tarPath});
    if (!proc.waitForFinished(15000) || proc.exitCode() != 0) {
        if (error) *error = QStringLiteral("Archive is invalid or could not be inspected with tar.");
        return false;
    }
    const QList<QByteArray> lines = proc.readAllStandardOutput().split('\n');
    for (const QByteArray& raw : lines) {
        const QString entry = QString::fromUtf8(raw).trimmed();
        if (entry.isEmpty()) continue;
        if (entry.startsWith('/') || entry.startsWith('\\')
            || entry.split('/').contains(QStringLiteral(".."))
            || entry.contains(QStringLiteral("\\..\\"))) {
            if (error) *error = QString("Rejected unsafe archive path: %1").arg(entry);
            return false;
        }
    }
    return true;
}

ModuleDescriptor ModuleManager::descriptor(const QString& id) const {
    for (const auto& d : catalog_) {
        if (d.id == id) return d;
    }
    return {};
}

bool ModuleManager::isInstalled(const QString& id) const {
    const QString dir = moduleDir(id);
    if (!QFileInfo::exists(dir + "/module.json")) return false;
    if (id == QLatin1String("soulseek")) {
        return QFileInfo::exists(dir + "/slsk_bridge.py")
            && QFileInfo::exists(dir + "/pynicotine/core.py");
    }
    if (id == QLatin1String("remix")) {
        const bool hasOrt = QFileInfo::exists(dir + "/lib/libonnxruntime.so")
                         || QFileInfo::exists(dir + "/libonnxruntime.so");
        const bool hasModel = QFileInfo::exists(dir + "/models/htdemucs.onnx")
                           || QFileInfo::exists(dir + "/htdemucs.onnx");
        return hasOrt && hasModel;
    }
    return true;
}

QString ModuleManager::installedVersion(const QString& id) const {
    if (!isInstalled(id)) return {};
    return readJsonVersion(moduleDir(id) + "/module.json");
}

void ModuleManager::fetchManifest(const QString& repoSlug) {
    const QString slug = repoSlug.trimmed();
    if (slug.isEmpty() || !slug.contains('/')) {
        emit manifestFailed(QStringLiteral("Enter a valid GitHub owner/repo slug."));
        return;
    }
    if (!QSslSocket::supportsSsl()) {
        emit manifestFailed(QString("TLS backend unavailable (%1).").arg(QSslSocket::activeBackend()));
        return;
    }
    const QUrl url(QString("https://github.com/%1/releases/latest/download/modules-manifest.json").arg(slug));
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kModuleUserAgent));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);

    QNetworkReply* reply = nam_->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit manifestFailed(reply->errorString());
            return;
        }
        std::vector<ModuleDescriptor> parsed;
        QString err;
        if (!parseManifestJson(reply->readAll(), parsed, &err)) {
            emit manifestFailed(err);
            return;
        }
        catalog_ = std::move(parsed);
        emit manifestUpdated(QString("Found %1 module(s) from GitHub Releases.").arg(catalog_.size()));
        emit modulesChanged();
    });
}

void ModuleManager::installFromRemote(const QString& id) {
    if (activeDownload_) {
        emit installFinished(id, false, QStringLiteral("Another module download is already running."));
        return;
    }
    const ModuleDescriptor d = descriptor(id);
    if (d.downloadUrl.isEmpty()) {
        emit installFinished(id, false, QStringLiteral("No download URL configured. Check Releases or install a local .tar.gz."));
        return;
    }
    if (!QSslSocket::supportsSsl()) {
        emit installFinished(id, false, QString("TLS backend unavailable (%1).").arg(QSslSocket::activeBackend()));
        return;
    }

    QDir().mkpath(modulesRoot());
    const QString tmpPath = modulesRoot() + "/." + id + ".download.tar.gz";
    auto* outFile = new QFile(tmpPath, this);
    if (!outFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        outFile->deleteLater();
        emit installFinished(id, false, QString("Cannot write temp file: %1").arg(outFile->errorString()));
        return;
    }

    QNetworkRequest req{QUrl(d.downloadUrl)};
    req.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kModuleUserAgent));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    activeDownloadId_ = id;
    activeDownload_ = nam_->get(req);
    inactivityTimer_->start();
    connect(activeDownload_, &QNetworkReply::readyRead, this, [this, outFile]() {
        if (activeDownload_) {
            inactivityTimer_->start();
            outFile->write(activeDownload_->readAll());
        }
    });
    connect(activeDownload_, &QNetworkReply::downloadProgress, this, [this, id](qint64 recv, qint64 tot) {
        inactivityTimer_->start();
        emit installProgress(id, recv, tot);
    });
    connect(activeDownload_, &QNetworkReply::finished, this, [this, id, d, outFile, tmpPath]() {
        inactivityTimer_->stop();
        QNetworkReply* reply = activeDownload_;
        activeDownload_ = nullptr;
        activeDownloadId_.clear();
        outFile->write(reply->readAll());
        outFile->close();
        outFile->deleteLater();

        const bool netOk = (reply->error() == QNetworkReply::NoError);
        const QString netErr = (reply->error() == QNetworkReply::OperationCanceledError)
            ? QStringLiteral("Download cancelled or timed out due to inactivity.")
            : reply->errorString();
        reply->deleteLater();

        if (!netOk) {
            QFile::remove(tmpPath);
            emit installFinished(id, false, netErr);
            return;
        }
        QString err;
        const bool ok = installFromTarball(id, tmpPath, d.sha256, &err);
        QFile::remove(tmpPath);
        emit installFinished(id, ok, ok ? QString("Installed %1 v%2.").arg(d.name, installedVersion(id)) : err);
    });
}

void ModuleManager::cancelInstall(const QString& id) {
    if (activeDownload_ && (id.isEmpty() || activeDownloadId_ == id)) {
        inactivityTimer_->stop();
        activeDownload_->abort();
    }
}

bool ModuleManager::installFromTarball(const QString& id,
                                       const QString& tarPath,
                                       const QString& expectedSha256,
                                       QString* error) {
    if (!QFileInfo::exists(tarPath)) {
        if (error) *error = QStringLiteral("Module archive does not exist.");
        return false;
    }
    if (!expectedSha256.trimmed().isEmpty()) {
        const QString actual = fileSha256Hex(tarPath);
        if (actual != expectedSha256.trimmed().toLower()) {
            if (error) *error = QString("SHA-256 mismatch (expected %1, got %2).")
                .arg(expectedSha256.left(12), actual.left(12));
            return false;
        }
    }
    if (!verifyArchivePathsSafe(tarPath, error)) {
        return false;
    }

    QDir().mkpath(modulesRoot());
    QTemporaryDir stageDir(modulesRoot() + "/.stage-XXXXXX");
    if (!stageDir.isValid()) {
        if (error) *error = QStringLiteral("Failed to create staging directory.");
        return false;
    }

    QProcess proc;
    proc.start("tar", {"-xzf", tarPath, "-C", stageDir.path()});
    if (!proc.waitForFinished(60000) || proc.exitCode() != 0) {
        if (error) *error = QString("tar extraction failed: %1").arg(QString::fromUtf8(proc.readAllStandardError()).trimmed());
        return false;
    }

    // Locate module.json at archive root or 1-level nested directory.
    QString payloadRoot;
    if (QFileInfo::exists(stageDir.path() + "/module.json")) {
        payloadRoot = stageDir.path();
    } else {
        QDir sd(stageDir.path());
        for (const QFileInfo& fi : sd.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (QFileInfo::exists(fi.absoluteFilePath() + "/module.json")) {
                payloadRoot = fi.absoluteFilePath();
                break;
            }
        }
    }
    if (payloadRoot.isEmpty()) {
        if (error) *error = QStringLiteral("Archive is missing module.json.");
        return false;
    }
    const QString pkgId = readJsonId(payloadRoot + "/module.json");
    if (!pkgId.isEmpty() && pkgId != id) {
        if (error) *error = QString("Archive module id '%1' does not match '%2'.").arg(pkgId, id);
        return false;
    }

    const QString dstDir = moduleDir(id);
    if (QDir(dstDir).exists()) {
        if (!QDir(dstDir).removeRecursively()) {
            if (error) *error = QStringLiteral("Could not replace existing module directory.");
            return false;
        }
    }

    if (!QDir().rename(payloadRoot, dstDir)) {
        // Fallback if staging dir is same root or cross-device
        QProcess cp;
        cp.start("cp", {"-a", payloadRoot, dstDir});
        if (!cp.waitForFinished(30000) || cp.exitCode() != 0) {
            if (error) *error = QStringLiteral("Failed to move extracted module into place.");
            return false;
        }
    }
    emit modulesChanged();
    return true;
}

bool ModuleManager::removeModule(const QString& id, QString* error) {
    const QString dstDir = moduleDir(id);
    if (!QDir(dstDir).exists()) {
        emit modulesChanged();
        return true;
    }
    if (!QDir(dstDir).removeRecursively()) {
        if (error) *error = QString("Failed to remove %1.").arg(dstDir);
        return false;
    }
    emit modulesChanged();
    return true;
}

} // namespace harmonious::ui
