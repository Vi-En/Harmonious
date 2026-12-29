#pragma once

#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QProcess>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QWidget>

#include <vector>

namespace harmonious::ui {

class IconButton;
class ModuleManager;
class SegmentedSwitchWidget;
class TactileToggleWidget;

// Full native Soulseek / Nicotine+ browser, transfers (downloads+uploads), wishlists, shares & user browse.
// Loaded exclusively from the optional GPLv3 Soulseek module (~/.local/share/harmonious/modules/soulseek/).
class SoulseekWidget : public QWidget {
    Q_OBJECT
public:
    explicit SoulseekWidget(ModuleManager* modules, QWidget* parent = nullptr);
    ~SoulseekWidget() override;

    void setDownloadFolder(const QString& dir);
    QString downloadFolder() const { return downloadDir_; }
    void refreshModuleAvailability();
    void shutdownBridge();

signals:
    void fileDownloaded(const QString& localPath);
    void downloadFolderChanged(const QString& dir);
    void openModulesSettingsRequested();

private:
    struct SearchHit {
        QString user;
        QString virtualPath;
        QString filename;
        QString ext;
        int64_t sizeBytes = 0;
        int bitrate = 0;
        int bitDepth = 0;
        int sampleRate = 0;
        int queueLen = 0;
        int speed = 0;
        bool freeSlot = false;
    };

    struct TransferRow {
        QString key;
        QString filename;
        QString user;
        QString virtualPath;
        QString status;
        int64_t current = 0;
        int64_t total = 0;
        int speed = 0;
    };

    struct ShareRow {
        QString virtualName;
        QString path;
        QString scope;
    };

    struct BrowseFile {
        QString virtualPath;
        QString folder;
        QString filename;
        QString ext;
        int64_t sizeBytes = 0;
        int bitrate = 0;
        int bitDepth = 0;
        int sampleRate = 0;
    };

    void ensureBridgeRunning();
    void sendJson(const QByteArray& line);
    void handleBridgeLine(const QByteArray& line);
    void performSearch();
    void applyFilterAndPopulate();
    void enqueueSelected();
    void enqueueFolderForHit(const SearchHit& hit);
    void enqueueBrowseSelected();
    void enqueueBrowseFolder(const QString& folder);
    void openConnectDialog();
    void updateTransferTable(QTableWidget* table, const std::vector<TransferRow>& rows);
    void updateSharesTable();
    void updateBrowseTable();
    QString locateBridgeScript() const;

    ModuleManager* modules_ = nullptr;
    QProcess* bridge_ = nullptr;
    bool bridgeReady_ = false;
    QList<QByteArray> pendingCmds_;
    QTimer* searchDebounceTimer_ = nullptr;
    bool freeSlotsOnly_ = false;
    bool connected_ = false;
    QString username_;
    QString downloadDir_;
    int filterMode_ = 0; // 0=All, 1=FLAC, 2=24-bit, 3=MP3 320

    QStackedWidget* rootStack_ = nullptr; // 0=Not Installed, 1=Live Client
    QLabel* missingNotice_ = nullptr;

    QLabel* statusLabel_ = nullptr;
    IconButton* connectBtn_ = nullptr;
    SegmentedSwitchWidget* modeTabs_ = nullptr;
    QStackedWidget* modeStack_ = nullptr;

    // Tab 0: Search
    QLineEdit* searchEdit_ = nullptr;
    SegmentedSwitchWidget* filterSeg_ = nullptr;
    TactileToggleWidget* freeSlotTog_ = nullptr;
    QTableWidget* resultsTable_ = nullptr;
    QLabel* noticeLabel_ = nullptr;

    // Tab 1: Transfers (Downloads + Uploads)
    QTableWidget* downloadsTable_ = nullptr;
    QTableWidget* uploadsTable_ = nullptr;

    // Tab 2: Wishlists
    QLineEdit* wishEdit_ = nullptr;
    QListWidget* wishList_ = nullptr;

    // Tab 3: Shares & Browse
    QTableWidget* sharesTable_ = nullptr;
    QLineEdit* browseUserEdit_ = nullptr;
    QTableWidget* browseTable_ = nullptr;
    QLabel* browseStatusLabel_ = nullptr;

    std::vector<SearchHit> allHits_;
    std::vector<SearchHit> shownHits_;
    std::vector<TransferRow> downloads_;
    std::vector<TransferRow> uploads_;
    std::vector<ShareRow> shares_;
    std::vector<BrowseFile> browsedFiles_;
    QString browsedUser_;
};

} // namespace harmonious::ui
