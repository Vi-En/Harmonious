#pragma once

#include <QObject>
#include <QString>

#include <cstdint>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace harmonious::ui {

struct ModuleDescriptor {
    QString id;          // "soulseek", "remix"
    QString name;
    QString version;
    QString license;     // "GPL-3.0-or-later", "MIT"
    QString description;
    QString downloadUrl;
    QString sha256;      // hex lowercase (optional for local side-load if empty)
    int64_t sizeBytes = 0;
};

// Manages optional GitHub Release modules (~/.local/share/harmonious/modules/<id>/).
class ModuleManager : public QObject {
    Q_OBJECT
public:
    explicit ModuleManager(QObject* parent = nullptr);

    static QString modulesRoot();
    static QString moduleDir(const QString& id);
    static std::vector<ModuleDescriptor> defaultCatalog();
    static bool parseManifestJson(const QByteArray& json, std::vector<ModuleDescriptor>& out, QString* error = nullptr);
    static QString fileSha256Hex(const QString& path);
    static bool verifyArchivePathsSafe(const QString& tarPath, QString* error = nullptr);

    const std::vector<ModuleDescriptor>& catalog() const { return catalog_; }
    ModuleDescriptor descriptor(const QString& id) const;

    bool isInstalled(const QString& id) const;
    QString installedVersion(const QString& id) const;

    void fetchManifest(const QString& repoSlug);
    void installFromRemote(const QString& id);
    void cancelInstall(const QString& id);
    bool installFromTarball(const QString& id,
                            const QString& tarPath,
                            const QString& expectedSha256 = {},
                            QString* error = nullptr);
    bool removeModule(const QString& id, QString* error = nullptr);

signals:
    void manifestUpdated(const QString& message);
    void manifestFailed(const QString& reason);
    void installProgress(const QString& id, qint64 received, qint64 total);
    void installFinished(const QString& id, bool ok, const QString& message);
    void modulesChanged();

private:
    QNetworkAccessManager* nam_ = nullptr;
    QNetworkReply* activeDownload_ = nullptr;
    QString activeDownloadId_;
    QTimer* inactivityTimer_ = nullptr;
    std::vector<ModuleDescriptor> catalog_;
};

} // namespace harmonious::ui
