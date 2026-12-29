#include "SoulseekWidget.h"
#include "IconButton.h"
#include "ModuleManager.h"
#include "Motion.h"
#include "SegmentedSwitchWidget.h"
#include "TactileToggleWidget.h"
#include "Theme.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>

namespace harmonious::ui {

namespace {
QString formatBytes(int64_t b) {
    if (b <= 0) return "—";
    if (b >= 1024LL * 1024 * 1024) return QString::number(static_cast<double>(b) / (1024.0 * 1024.0 * 1024.0), 'f', 2) + " GB";
    if (b >= 1024 * 1024) return QString::number(static_cast<double>(b) / (1024.0 * 1024.0), 'f', 1) + " MB";
    return QString::number(b / 1024) + " KB";
}

QString formatHitQuality(const QString& ext, int bitDepth, int sampleRate, int bitrate) {
    QString fmt = ext.toUpper();
    if (bitDepth > 0 && sampleRate > 0) {
        fmt += QString(" %1b/%2k").arg(bitDepth).arg(sampleRate / 1000.0, 0, 'f', 1);
    } else if (bitrate > 0) {
        fmt += QString(" %1k").arg(bitrate);
    }
    return fmt;
}
} // namespace

SoulseekWidget::SoulseekWidget(ModuleManager* modules, QWidget* parent)
    : QWidget(parent), modules_(modules) {
    downloadDir_ = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (downloadDir_.isEmpty()) downloadDir_ = QDir::homePath() + "/Music";
    searchDebounceTimer_ = new QTimer(this);
    searchDebounceTimer_->setSingleShot(true);
    searchDebounceTimer_->setInterval(180);
    connect(searchDebounceTimer_, &QTimer::timeout, this, &SoulseekWidget::applyFilterAndPopulate);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Unified 52px header
    auto* hdr = new QWidget();
    hdr->setFixedHeight(52);
    auto* hLay = new QHBoxLayout(hdr);
    hLay->setContentsMargins(24, 0, 24, 0);
    hLay->setSpacing(12);

    auto* title = new QLabel("Soulseek");
    title->setObjectName("viewTitle");
    hLay->addWidget(title);

    statusLabel_ = new QLabel("Disconnected");
    statusLabel_->setObjectName("subtle");
    hLay->addWidget(statusLabel_);
    hLay->addStretch();

    auto* dirBtn = new IconButton(IconId::Folder, "Folder", IconButton::Style::Ghost);
    dirBtn->setFixedHeight(28);
    dirBtn->setIconSizePx(14);
    dirBtn->setToolTip("Set download folder (auto-indexed into Library)");
    connect(dirBtn, &IconButton::clicked, this, [this]() {
        const QString d = QFileDialog::getExistingDirectory(this, "Soulseek Download Folder", downloadDir_);
        if (!d.isEmpty()) {
            setDownloadFolder(d);
            emit downloadFolderChanged(d);
        }
    });
    hLay->addWidget(dirBtn);

    connectBtn_ = new IconButton(IconId::Globe, "Connect", IconButton::Style::Tonal);
    connectBtn_->setFixedHeight(28);
    connectBtn_->setIconSizePx(14);
    connect(connectBtn_, &IconButton::clicked, this, &SoulseekWidget::openConnectDialog);
    hLay->addWidget(connectBtn_);
    root->addWidget(hdr);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    root->addWidget(div);

    rootStack_ = new QStackedWidget();

    // === PAGE 0: Module Not Installed Stage ===
    {
        auto* miss = new QWidget();
        auto* mLay = new QVBoxLayout(miss);
        mLay->addStretch(1);

        auto* card = new QFrame();
        card->setObjectName("rackModule");
        card->setFixedWidth(516);
        auto* cLay = new QVBoxLayout(card);
        cLay->setContentsMargins(28, 24, 28, 24);
        cLay->setSpacing(12);

        auto* k = new QLabel("OPTIONAL MODULE  ·  GPL-3.0-OR-LATER");
        k->setObjectName("sectionLabel");
        cLay->addWidget(k);

        auto* h = new QLabel("Soulseek Module Not Installed");
        h->setFont(makeUiFont(18, QFont::DemiBold));
        cLay->addWidget(h);

        auto* desc = new QLabel(
            "Install the optional headless Nicotine+ module to search, download, upload, manage shared folders, "
            "track wishlists, and browse user libraries natively. Keeping it modular keeps the core player "
            "MIT-licensed and lean.");
        desc->setObjectName("muted");
        desc->setWordWrap(true);
        desc->setFixedWidth(460);
        desc->setMinimumHeight(68);
        desc->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        cLay->addWidget(desc);

        missingNotice_ = new QLabel();
        missingNotice_->setObjectName("subtle");
        missingNotice_->setWordWrap(true);
        missingNotice_->hide();
        cLay->addWidget(missingNotice_);

        auto* btnRow = new QHBoxLayout();
        btnRow->setSpacing(10);
        auto* openSettingsBtn = new QPushButton("Open Settings && Modules");
        connect(openSettingsBtn, &QPushButton::clicked, this, &SoulseekWidget::openModulesSettingsRequested);
        auto* localBtn = new IconButton(IconId::Download, "Install .tar.gz", IconButton::Style::Tonal);
        localBtn->setFixedHeight(32);
        connect(localBtn, &IconButton::clicked, this, [this]() {
            if (!modules_) return;
            const QString f = QFileDialog::getOpenFileName(this, "Install Soulseek Module", "", "Module Archive (*.tar.gz *.tgz)");
            if (f.isEmpty()) return;
            QString err;
            if (!modules_->installFromTarball("soulseek", f, {}, &err)) {
                missingNotice_->setText(err);
                missingNotice_->show();
            } else {
                missingNotice_->clear();
                missingNotice_->hide();
                refreshModuleAvailability();
            }
        });
        btnRow->addWidget(openSettingsBtn);
        btnRow->addWidget(localBtn);
        btnRow->addStretch();
        cLay->addLayout(btnRow);

        mLay->addWidget(card, 0, Qt::AlignHCenter);
        mLay->addStretch(1);
        rootStack_->addWidget(miss);
    }

    // === PAGE 1: Full 4-Tab Native Soulseek Client ===
    {
        auto* live = new QWidget();
        auto* lLay = new QVBoxLayout(live);
        lLay->setContentsMargins(24, 14, 24, 14);
        lLay->setSpacing(12);

        auto* topNav = new QHBoxLayout();
        modeTabs_ = new SegmentedSwitchWidget({"Search", "Transfers", "Wishlists", "Shares & Browse"});
        modeTabs_->setCompact(true);
        connect(modeTabs_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
            modeStack_->setCurrentIndex(idx);
            if (idx == 2) sendJson(QJsonDocument(QJsonObject{{"cmd", "list_wishes"}}).toJson(QJsonDocument::Compact));
            if (idx == 3) sendJson(QJsonDocument(QJsonObject{{"cmd", "get_shares"}}).toJson(QJsonDocument::Compact));
        });
        topNav->addWidget(modeTabs_);
        topNav->addStretch();
        noticeLabel_ = new QLabel("Optional headless Nicotine+ module active.");
        noticeLabel_->setObjectName("subtle");
        topNav->addWidget(noticeLabel_);
        lLay->addLayout(topNav);

        modeStack_ = new QStackedWidget();

        // --- TAB 0: Search ---
        {
            auto* p = new QWidget();
            auto* pLay = new QVBoxLayout(p);
            pLay->setContentsMargins(0, 0, 0, 0);
            pLay->setSpacing(10);

            auto* sRow = new QHBoxLayout();
            sRow->setSpacing(10);
            searchEdit_ = new QLineEdit();
            searchEdit_->setPlaceholderText("Search Soulseek (artist, album, track)...");
            searchEdit_->setFixedHeight(32);
            searchEdit_->setClearButtonEnabled(true);
            connect(searchEdit_, &QLineEdit::returnPressed, this, &SoulseekWidget::performSearch);
            sRow->addWidget(searchEdit_, 1);

            filterSeg_ = new SegmentedSwitchWidget({"All", "FLAC", "24-bit", "MP3 320"});
            filterSeg_->setCompact(true);
            connect(filterSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
                filterMode_ = idx;
                applyFilterAndPopulate();
            });
            sRow->addWidget(filterSeg_);

            freeSlotTog_ = new TactileToggleWidget("Free Slots");
            freeSlotTog_->setToolTip("Show only peers with an immediately free upload slot");
            connect(freeSlotTog_, &TactileToggleWidget::toggled, this, [this](bool on) {
                freeSlotsOnly_ = on;
                applyFilterAndPopulate();
            });
            sRow->addWidget(freeSlotTog_);

            auto* searchBtn = new IconButton(IconId::Search, "Search", IconButton::Style::Tonal);
            searchBtn->setFixedHeight(32);
            searchBtn->setIconSizePx(14);
            connect(searchBtn, &IconButton::clicked, this, &SoulseekWidget::performSearch);
            sRow->addWidget(searchBtn);
            pLay->addLayout(sRow);

            auto* rHdr = new QHBoxLayout();
            auto* rTitle = new QLabel("SEARCH RESULTS");
            rTitle->setObjectName("sectionLabel");
            rHdr->addWidget(rTitle);
            rHdr->addStretch();
            auto* dlBtn = new IconButton(IconId::Download, "Download Selected", IconButton::Style::Tonal);
            dlBtn->setFixedHeight(26);
            dlBtn->setIconSizePx(13);
            connect(dlBtn, &IconButton::clicked, this, &SoulseekWidget::enqueueSelected);
            rHdr->addWidget(dlBtn);
            pLay->addLayout(rHdr);

            resultsTable_ = new QTableWidget(0, 6);
            resultsTable_->setHorizontalHeaderLabels({"FILE", "FORMAT", "SIZE", "USER", "QUEUE", "SPEED"});
            resultsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
            resultsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            resultsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
            resultsTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
            resultsTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
            resultsTable_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
            resultsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
            resultsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            resultsTable_->setShowGrid(false);
            resultsTable_->setSortingEnabled(true);
            resultsTable_->verticalHeader()->setVisible(false);
            resultsTable_->verticalHeader()->setDefaultSectionSize(34);
            resultsTable_->setContextMenuPolicy(Qt::CustomContextMenu);
            SmoothScrollFilter::attach(resultsTable_);
            connect(resultsTable_, &QTableWidget::cellDoubleClicked, this, [this](int, int) { enqueueSelected(); });
            connect(resultsTable_, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
                const int row = resultsTable_->rowAt(pos.y());
                if (row < 0) return;
                const int hitIdx = resultsTable_->item(row, 0)->data(Qt::UserRole).toInt();
                if (hitIdx < 0 || hitIdx >= static_cast<int>(shownHits_.size())) return;
                const SearchHit h = shownHits_[hitIdx];
                QMenu menu(this);
                QAction* dlAct = menu.addAction("Download Selected");
                QAction* dlFldAct = menu.addAction("Download Entire Folder");
                QAction* brAct = menu.addAction("Browse User's Files");
                QAction* wlAct = menu.addAction("Add Query to Wishlist");
                QAction* ch = menu.exec(resultsTable_->viewport()->mapToGlobal(pos));
                if (ch == dlAct) enqueueSelected();
                else if (ch == dlFldAct) enqueueFolderForHit(h);
                else if (ch == brAct) {
                    browseUserEdit_->setText(h.user);
                    modeTabs_->setCurrentIndex(3);
                    modeStack_->setCurrentIndex(3);
                    ensureBridgeRunning();
                    sendJson(QJsonDocument(QJsonObject{{"cmd", "browse_user"}, {"user", h.user}}).toJson(QJsonDocument::Compact));
                    browseStatusLabel_->setText(QString("Requesting file list from %1...").arg(h.user));
                } else if (ch == wlAct && !searchEdit_->text().trimmed().isEmpty()) {
                    ensureBridgeRunning();
                    sendJson(QJsonDocument(QJsonObject{{"cmd", "add_wish"}, {"term", searchEdit_->text().trimmed()}}).toJson(QJsonDocument::Compact));
                }
            });
            pLay->addWidget(resultsTable_, 1);
            modeStack_->addWidget(p);
        }

        // --- TAB 1: Transfers (Downloads + Uploads) ---
        {
            auto* split = new QSplitter(Qt::Vertical);
            split->setHandleWidth(1);
            split->setChildrenCollapsible(false);

            auto* dWrap = new QWidget();
            auto* dLay = new QVBoxLayout(dWrap);
            dLay->setContentsMargins(0, 0, 0, 8);
            dLay->setSpacing(6);
            auto* dHdr = new QHBoxLayout();
            auto* dTitle = new QLabel("DOWNLOADS");
            dTitle->setObjectName("sectionLabel");
            dHdr->addWidget(dTitle);
            dHdr->addStretch();
            auto* retryBtn = new QPushButton("Retry");
            connect(retryBtn, &QPushButton::clicked, this, [this]() {
                const int r = downloadsTable_->currentRow();
                if (r < 0 || r >= static_cast<int>(downloads_.size())) return;
                sendJson(QJsonDocument(QJsonObject{{"cmd", "retry_download"}, {"user", downloads_[r].user}, {"virtual_path", downloads_[r].virtualPath}}).toJson(QJsonDocument::Compact));
            });
            auto* cancelBtn = new QPushButton("Cancel");
            connect(cancelBtn, &QPushButton::clicked, this, [this]() {
                const int r = downloadsTable_->currentRow();
                if (r < 0 || r >= static_cast<int>(downloads_.size())) return;
                sendJson(QJsonDocument(QJsonObject{{"cmd", "cancel_download"}, {"user", downloads_[r].user}, {"virtual_path", downloads_[r].virtualPath}}).toJson(QJsonDocument::Compact));
            });
            auto* clearBtn = new QPushButton("Clear Finished");
            connect(clearBtn, &QPushButton::clicked, this, [this]() {
                sendJson(QJsonDocument(QJsonObject{{"cmd", "clear_finished"}}).toJson(QJsonDocument::Compact));
                downloads_.erase(std::remove_if(downloads_.begin(), downloads_.end(),
                    [](const TransferRow& tr) { return tr.status == "Finished"; }), downloads_.end());
                updateTransferTable(downloadsTable_, downloads_);
            });
            dHdr->addWidget(retryBtn);
            dHdr->addWidget(cancelBtn);
            dHdr->addWidget(clearBtn);
            dLay->addLayout(dHdr);

            downloadsTable_ = new QTableWidget(0, 6);
            downloadsTable_->setHorizontalHeaderLabels({"FILE", "USER", "STATUS", "PROGRESS", "SPEED", "ETA"});
            downloadsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
            downloadsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            downloadsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
            downloadsTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
            downloadsTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
            downloadsTable_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
            downloadsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
            downloadsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            downloadsTable_->setShowGrid(false);
            downloadsTable_->verticalHeader()->setVisible(false);
            downloadsTable_->verticalHeader()->setDefaultSectionSize(32);
            SmoothScrollFilter::attach(downloadsTable_);
            dLay->addWidget(downloadsTable_, 1);

            auto* uWrap = new QWidget();
            auto* uLay = new QVBoxLayout(uWrap);
            uLay->setContentsMargins(0, 10, 0, 0);
            uLay->setSpacing(6);
            auto* uTitle = new QLabel("UPLOADS");
            uTitle->setObjectName("sectionLabel");
            uLay->addWidget(uTitle);

            uploadsTable_ = new QTableWidget(0, 6);
            uploadsTable_->setHorizontalHeaderLabels({"FILE", "USER", "STATUS", "PROGRESS", "SPEED", "ETA"});
            uploadsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
            uploadsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            uploadsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
            uploadsTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
            uploadsTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
            uploadsTable_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
            uploadsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
            uploadsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            uploadsTable_->setShowGrid(false);
            uploadsTable_->verticalHeader()->setVisible(false);
            uploadsTable_->verticalHeader()->setDefaultSectionSize(30);
            SmoothScrollFilter::attach(uploadsTable_);
            uLay->addWidget(uploadsTable_, 1);

            split->addWidget(dWrap);
            split->addWidget(uWrap);
            split->setStretchFactor(0, 3);
            split->setStretchFactor(1, 2);
            modeStack_->addWidget(split);
        }

        // --- TAB 2: Wishlists ---
        {
            auto* p = new QWidget();
            auto* pLay = new QVBoxLayout(p);
            pLay->setContentsMargins(0, 0, 0, 0);
            pLay->setSpacing(10);

            auto* row = new QHBoxLayout();
            wishEdit_ = new QLineEdit();
            wishEdit_->setPlaceholderText("Add wishlist search term (auto-checked by Soulseek server)...");
            wishEdit_->setFixedHeight(32);
            auto* addBtn = new IconButton(IconId::Plus, "Add Wish", IconButton::Style::Tonal);
            addBtn->setFixedHeight(32);
            auto addWishFn = [this]() {
                const QString term = wishEdit_->text().trimmed();
                if (term.isEmpty()) return;
                ensureBridgeRunning();
                sendJson(QJsonDocument(QJsonObject{{"cmd", "add_wish"}, {"term", term}}).toJson(QJsonDocument::Compact));
                wishEdit_->clear();
            };
            connect(wishEdit_, &QLineEdit::returnPressed, this, addWishFn);
            connect(addBtn, &IconButton::clicked, this, addWishFn);
            auto* remBtn = new QPushButton("Remove");
            connect(remBtn, &QPushButton::clicked, this, [this]() {
                auto* it = wishList_->currentItem();
                if (!it) return;
                sendJson(QJsonDocument(QJsonObject{{"cmd", "remove_wish"}, {"term", it->text()}}).toJson(QJsonDocument::Compact));
            });
            row->addWidget(wishEdit_, 1);
            row->addWidget(addBtn);
            row->addWidget(remBtn);
            pLay->addLayout(row);

            wishList_ = new QListWidget();
            SmoothScrollFilter::attach(wishList_);
            connect(wishList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
                if (!it) return;
                searchEdit_->setText(it->text());
                modeTabs_->setCurrentIndex(0);
                modeStack_->setCurrentIndex(0);
                performSearch();
            });
            pLay->addWidget(wishList_, 1);
            modeStack_->addWidget(p);
        }

        // --- TAB 3: Shared Folders & User Browse ---
        {
            auto* split = new QSplitter(Qt::Vertical);
            split->setHandleWidth(1);
            split->setChildrenCollapsible(false);

            auto* sWrap = new QWidget();
            auto* sLay = new QVBoxLayout(sWrap);
            sLay->setContentsMargins(0, 0, 0, 8);
            sLay->setSpacing(6);
            auto* sHdr = new QHBoxLayout();
            auto* sTitle = new QLabel("SHARED FOLDERS");
            sTitle->setObjectName("sectionLabel");
            sHdr->addWidget(sTitle);
            sHdr->addStretch();
            auto* addSh = new IconButton(IconId::FolderPlus, "Add Share", IconButton::Style::Tonal);
            addSh->setFixedHeight(26);
            connect(addSh, &IconButton::clicked, this, [this]() {
                const QString d = QFileDialog::getExistingDirectory(this, "Share Local Music Folder");
                if (d.isEmpty()) return;
                ensureBridgeRunning();
                sendJson(QJsonDocument(QJsonObject{{"cmd", "add_share"}, {"path", d}}).toJson(QJsonDocument::Compact));
            });
            auto* remSh = new QPushButton("Remove");
            connect(remSh, &QPushButton::clicked, this, [this]() {
                const int r = sharesTable_->currentRow();
                if (r < 0 || r >= static_cast<int>(shares_.size())) return;
                sendJson(QJsonDocument(QJsonObject{{"cmd", "remove_share"}, {"path", shares_[r].path}}).toJson(QJsonDocument::Compact));
            });
            auto* resSh = new QPushButton("Rescan");
            connect(resSh, &QPushButton::clicked, this, [this]() {
                ensureBridgeRunning();
                sendJson(QJsonDocument(QJsonObject{{"cmd", "rescan_shares"}}).toJson(QJsonDocument::Compact));
            });
            sHdr->addWidget(addSh);
            sHdr->addWidget(remSh);
            sHdr->addWidget(resSh);
            sLay->addLayout(sHdr);

            sharesTable_ = new QTableWidget(0, 3);
            sharesTable_->setHorizontalHeaderLabels({"VIRTUAL NAME", "LOCAL PATH", "SCOPE"});
            sharesTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
            sharesTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
            sharesTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
            sharesTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
            sharesTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            sharesTable_->setShowGrid(false);
            sharesTable_->verticalHeader()->setVisible(false);
            sharesTable_->verticalHeader()->setDefaultSectionSize(30);
            SmoothScrollFilter::attach(sharesTable_);
            sLay->addWidget(sharesTable_, 1);

            auto* bWrap = new QWidget();
            auto* bLay = new QVBoxLayout(bWrap);
            bLay->setContentsMargins(0, 10, 0, 0);
            bLay->setSpacing(6);
            auto* bHdr = new QHBoxLayout();
            auto* bTitle = new QLabel("USER BROWSE");
            bTitle->setObjectName("sectionLabel");
            bHdr->addWidget(bTitle);
            browseUserEdit_ = new QLineEdit();
            browseUserEdit_->setPlaceholderText("Soulseek username...");
            browseUserEdit_->setFixedWidth(200);
            browseUserEdit_->setFixedHeight(28);
            auto* browseBtn = new QPushButton("Browse");
            auto doBrowse = [this]() {
                const QString u = browseUserEdit_->text().trimmed();
                if (u.isEmpty()) return;
                ensureBridgeRunning();
                sendJson(QJsonDocument(QJsonObject{{"cmd", "browse_user"}, {"user", u}}).toJson(QJsonDocument::Compact));
                browseStatusLabel_->setText(QString("Requesting file list from %1...").arg(u));
            };
            connect(browseUserEdit_, &QLineEdit::returnPressed, this, doBrowse);
            connect(browseBtn, &QPushButton::clicked, this, doBrowse);
            browseStatusLabel_ = new QLabel();
            browseStatusLabel_->setObjectName("subtle");
            auto* brDlBtn = new IconButton(IconId::Download, "Download Selected", IconButton::Style::Tonal);
            brDlBtn->setFixedHeight(26);
            connect(brDlBtn, &IconButton::clicked, this, &SoulseekWidget::enqueueBrowseSelected);

            bHdr->addWidget(browseUserEdit_);
            bHdr->addWidget(browseBtn);
            bHdr->addWidget(browseStatusLabel_, 1);
            bHdr->addWidget(brDlBtn);
            bLay->addLayout(bHdr);

            browseTable_ = new QTableWidget(0, 4);
            browseTable_->setHorizontalHeaderLabels({"FOLDER", "FILE", "FORMAT", "SIZE"});
            browseTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
            browseTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
            browseTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
            browseTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
            browseTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
            browseTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            browseTable_->setShowGrid(false);
            browseTable_->verticalHeader()->setVisible(false);
            browseTable_->verticalHeader()->setDefaultSectionSize(30);
            SmoothScrollFilter::attach(browseTable_);
            browseTable_->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(browseTable_, &QTableWidget::cellDoubleClicked, this, [this](int, int) { enqueueBrowseSelected(); });
            connect(browseTable_, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
                const int row = browseTable_->rowAt(pos.y());
                if (row < 0 || row >= static_cast<int>(browsedFiles_.size())) return;
                const QString folder = browsedFiles_[row].folder;
                QMenu menu(this);
                QAction* dlAct = menu.addAction("Download Selected");
                QAction* fldAct = menu.addAction("Download Entire Folder");
                QAction* ch = menu.exec(browseTable_->viewport()->mapToGlobal(pos));
                if (ch == dlAct) enqueueBrowseSelected();
                else if (ch == fldAct) enqueueBrowseFolder(folder);
            });
            bLay->addWidget(browseTable_, 1);

            split->addWidget(sWrap);
            split->addWidget(bWrap);
            split->setStretchFactor(0, 1);
            split->setStretchFactor(1, 2);
            modeStack_->addWidget(split);
        }

        lLay->addWidget(modeStack_, 1);
        rootStack_->addWidget(live);
    }

    root->addWidget(rootStack_, 1);

    if (modules_) {
        connect(modules_, &ModuleManager::modulesChanged, this, &SoulseekWidget::refreshModuleAvailability);
    }
    refreshModuleAvailability();
}

SoulseekWidget::~SoulseekWidget() {
    shutdownBridge();
}

void SoulseekWidget::refreshModuleAvailability() {
    const bool installed = !locateBridgeScript().isEmpty();
    rootStack_->setCurrentIndex(installed ? 1 : 0);
    connectBtn_->setEnabled(installed);
    if (!installed) {
        shutdownBridge();
        statusLabel_->setText("Module not installed");
    } else if (!connected_) {
        statusLabel_->setText("Disconnected");
    }
}

void SoulseekWidget::setDownloadFolder(const QString& dir) {
    downloadDir_ = dir;
    if (bridgeReady_) {
        QJsonObject obj{{"cmd", "set_download_dir"}, {"path", downloadDir_}};
        sendJson(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    }
}

void SoulseekWidget::shutdownBridge() {
    if (!bridge_) return;
    if (bridge_->state() != QProcess::NotRunning) {
        sendJson("{\"cmd\":\"quit\"}");
        bridge_->waitForFinished(1200);
        if (bridge_->state() != QProcess::NotRunning) bridge_->kill();
    }
    bridge_->deleteLater();
    bridge_ = nullptr;
    bridgeReady_ = false;
    connected_ = false;
}

QString SoulseekWidget::locateBridgeScript() const {
    const QString envPath = qEnvironmentVariable("HARMONIOUS_BRIDGE");
    if (!envPath.isEmpty() && QFileInfo::exists(envPath)) return envPath;
    if (modules_ && modules_->isInstalled("soulseek")) {
        const QString modPath = modules_->moduleDir("soulseek") + "/slsk_bridge.py";
        if (QFileInfo::exists(modPath)) return modPath;
    }
    return {};
}

void SoulseekWidget::ensureBridgeRunning() {
    if (bridge_ && bridge_->state() != QProcess::NotRunning) return;

    const QString script = locateBridgeScript();
    if (script.isEmpty()) {
        refreshModuleAvailability();
        return;
    }

    bridge_ = new QProcess(this);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONDONTWRITEBYTECODE", "1");
    bridge_->setProcessEnvironment(env);
    bridge_->setProgram("python3");
    bridge_->setArguments({"-u", script});
    connect(bridge_, &QProcess::readyReadStandardOutput, this, [this]() {
        while (bridge_ && bridge_->canReadLine()) {
            handleBridgeLine(bridge_->readLine().trimmed());
        }
    });
    connect(bridge_, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        bridgeReady_ = false;
        connected_ = false;
        statusLabel_->setText("Disconnected");
        connectBtn_->setCustomText("Connect");
    });
    bridge_->start();
}

void SoulseekWidget::sendJson(const QByteArray& line) {
    // Queue outgoing JSON commands until the Python bridge emits {"event":"ready"} (fixes first-click Connect drop!).
    if (!bridge_ || bridge_->state() != QProcess::Running || !bridgeReady_) {
        pendingCmds_.append(line);
        return;
    }
    bridge_->write(line + "\n");
}

void SoulseekWidget::openConnectDialog() {
    if (connected_) {
        sendJson("{\"cmd\":\"disconnect\"}");
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle("Connect to Soulseek");
    dlg.setMinimumWidth(360);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(20, 18, 20, 18);
    lay->setSpacing(12);

    auto* hint = new QLabel("Leave blank to reuse saved credentials from ~/.config/nicotine/config.");
    hint->setObjectName("subtle");
    hint->setWordWrap(true);
    lay->addWidget(hint);

    auto* form = new QFormLayout();
    auto* userEdit = new QLineEdit();
    userEdit->setPlaceholderText("Soulseek username");
    auto* passEdit = new QLineEdit();
    passEdit->setEchoMode(QLineEdit::Password);
    passEdit->setPlaceholderText("Password");
    form->addRow("Username", userEdit);
    form->addRow("Password", passEdit);
    lay->addLayout(form);

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* goBtn = new QPushButton("Connect");
    goBtn->setDefault(true);
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(goBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(goBtn);
    lay->addLayout(btnRow);

    if (dlg.exec() != QDialog::Accepted) return;

    ensureBridgeRunning();
    statusLabel_->setText("Connecting...");
    QJsonObject obj{
        {"cmd", "connect"},
        {"username", userEdit->text().trimmed()},
        {"password", passEdit->text()},
        {"download_dir", downloadDir_}
    };
    sendJson(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void SoulseekWidget::performSearch() {
    const QString term = searchEdit_->text().trimmed();
    if (term.isEmpty()) return;
    if (!connected_) {
        noticeLabel_->setText("Connect to Soulseek first before searching.");
        return;
    }
    allHits_.clear();
    shownHits_.clear();
    resultsTable_->setRowCount(0);
    noticeLabel_->setText(QString("Searching for \"%1\"...").arg(term));
    QJsonObject obj{{"cmd", "search"}, {"term", term}};
    sendJson(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void SoulseekWidget::applyFilterAndPopulate() {
    shownHits_.clear();
    for (const auto& h : allHits_) {
        if (filterMode_ == 1 && h.ext != "flac") continue;
        if (filterMode_ == 2 && !(h.bitDepth >= 24 || h.sampleRate > 48000)) continue;
        if (filterMode_ == 3 && !(h.ext == "mp3" && h.bitrate >= 320)) continue;
        if (freeSlotsOnly_ && !h.freeSlot) continue;
        shownHits_.push_back(h);
    }

    resultsTable_->setSortingEnabled(false);
    resultsTable_->setRowCount(static_cast<int>(shownHits_.size()));
    for (int i = 0; i < static_cast<int>(shownHits_.size()); ++i) {
        const auto& h = shownHits_[i];
        auto* fItem = new QTableWidgetItem(h.filename);
        fItem->setData(Qt::UserRole, i);
        resultsTable_->setItem(i, 0, fItem);

        auto* qItem = new QTableWidgetItem(formatHitQuality(h.ext, h.bitDepth, h.sampleRate, h.bitrate));
        qItem->setFont(makeMonoFont(11, false));
        resultsTable_->setItem(i, 1, qItem);

        auto* sItem = new QTableWidgetItem(formatBytes(h.sizeBytes));
        sItem->setFont(makeMonoFont(11, false));
        resultsTable_->setItem(i, 2, sItem);

        resultsTable_->setItem(i, 3, new QTableWidgetItem(h.user));
        resultsTable_->setItem(i, 4, new QTableWidgetItem(h.freeSlot ? "Free" : QString::number(h.queueLen)));
        resultsTable_->setItem(i, 5, new QTableWidgetItem(h.speed > 0 ? QString("%1 KB/s").arg(h.speed / 1024) : "—"));
    }
    resultsTable_->setSortingEnabled(true);
    noticeLabel_->setText(QString("%1 matching result(s).").arg(shownHits_.size()));
}

void SoulseekWidget::enqueueSelected() {
    auto* sm = resultsTable_->selectionModel();
    if (!sm) return;
    int queued = 0;
    for (const QModelIndex& idx : sm->selectedRows()) {
        const int hitIdx = resultsTable_->item(idx.row(), 0)->data(Qt::UserRole).toInt();
        if (hitIdx < 0 || hitIdx >= static_cast<int>(shownHits_.size())) continue;
        const auto& h = shownHits_[hitIdx];
        QJsonObject obj{
            {"cmd", "download"},
            {"user", h.user},
            {"virtual_path", h.virtualPath},
            {"size", static_cast<qint64>(h.sizeBytes)},
            {"download_dir", downloadDir_}
        };
        sendJson(QJsonDocument(obj).toJson(QJsonDocument::Compact));
        ++queued;
    }
    if (queued > 0) noticeLabel_->setText(QString("Queued %1 download(s).").arg(queued));
}

void SoulseekWidget::enqueueFolderForHit(const SearchHit& hit) {
    auto remoteDirOf = [](const QString& vp) {
        const int bs = vp.lastIndexOf('\\');
        const int fs = vp.lastIndexOf('/');
        const int cut = std::max(bs, fs);
        return cut >= 0 ? vp.left(cut) : QString();
    };
    const QString targetDir = remoteDirOf(hit.virtualPath);
    QJsonArray files;
    for (const auto& h : allHits_) {
        if (h.user == hit.user && remoteDirOf(h.virtualPath) == targetDir) {
            files.append(QJsonObject{{"virtual_path", h.virtualPath}, {"size", static_cast<qint64>(h.sizeBytes)}});
        }
    }
    if (files.isEmpty()) return;
    QJsonObject obj{
        {"cmd", "download_folder"},
        {"user", hit.user},
        {"subfolder", targetDir},
        {"files", files},
        {"download_dir", downloadDir_}
    };
    sendJson(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    noticeLabel_->setText(QString("Queued folder (%1 files) from %2.").arg(files.size()).arg(hit.user));
}

void SoulseekWidget::enqueueBrowseFolder(const QString& folder) {
    if (browsedUser_.isEmpty() || folder.isEmpty()) return;
    QJsonArray files;
    for (const auto& bf : browsedFiles_) {
        if (bf.folder == folder) {
            files.append(QJsonObject{{"virtual_path", bf.virtualPath}, {"size", static_cast<qint64>(bf.sizeBytes)}});
        }
    }
    if (files.isEmpty()) return;
    QJsonObject obj{
        {"cmd", "download_folder"},
        {"user", browsedUser_},
        {"subfolder", folder},
        {"files", files},
        {"download_dir", downloadDir_}
    };
    sendJson(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    browseStatusLabel_->setText(QString("Queued folder (%1 files).").arg(files.size()));
}

void SoulseekWidget::enqueueBrowseSelected() {
    auto* sm = browseTable_->selectionModel();
    if (!sm || browsedUser_.isEmpty()) return;
    int queued = 0;
    for (const QModelIndex& idx : sm->selectedRows()) {
        const int r = idx.row();
        if (r < 0 || r >= static_cast<int>(browsedFiles_.size())) continue;
        const auto& bf = browsedFiles_[r];
        QJsonObject obj{
            {"cmd", "download"},
            {"user", browsedUser_},
            {"virtual_path", bf.virtualPath},
            {"size", static_cast<qint64>(bf.sizeBytes)},
            {"download_dir", downloadDir_}
        };
        sendJson(QJsonDocument(obj).toJson(QJsonDocument::Compact));
        ++queued;
    }
    if (queued > 0) browseStatusLabel_->setText(QString("Queued %1 file(s).").arg(queued));
}

void SoulseekWidget::updateTransferTable(QTableWidget* table, const std::vector<TransferRow>& rows) {
    table->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const auto& tr = rows[i];
        table->setItem(i, 0, new QTableWidgetItem(tr.filename));
        table->setItem(i, 1, new QTableWidgetItem(tr.user));
        table->setItem(i, 2, new QTableWidgetItem(tr.status));
        const QString pct = (tr.total > 0)
            ? QString("%1%").arg(std::clamp(static_cast<int>((tr.current * 100) / tr.total), 0, 100))
            : "—";
        auto* pItem = new QTableWidgetItem(pct);
        pItem->setFont(makeMonoFont(11, false));
        table->setItem(i, 3, pItem);
        auto* spItem = new QTableWidgetItem(tr.speed > 0 ? QString("%1 KB/s").arg(tr.speed / 1024) : "—");
        spItem->setFont(makeMonoFont(11, false));
        table->setItem(i, 4, spItem);
        QString etaStr = QStringLiteral("—");
        if (tr.speed > 0 && tr.total > tr.current) {
            const int64_t secs = (tr.total - tr.current) / tr.speed;
            etaStr = QString("%1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QLatin1Char('0'));
        }
        auto* etaItem = new QTableWidgetItem(etaStr);
        etaItem->setFont(makeMonoFont(11, false));
        table->setItem(i, 5, etaItem);
    }
}

void SoulseekWidget::updateSharesTable() {
    sharesTable_->setRowCount(static_cast<int>(shares_.size()));
    for (int i = 0; i < static_cast<int>(shares_.size()); ++i) {
        sharesTable_->setItem(i, 0, new QTableWidgetItem(shares_[i].virtualName));
        sharesTable_->setItem(i, 1, new QTableWidgetItem(shares_[i].path));
        sharesTable_->setItem(i, 2, new QTableWidgetItem(shares_[i].scope));
    }
}

void SoulseekWidget::updateBrowseTable() {
    browseTable_->setRowCount(static_cast<int>(browsedFiles_.size()));
    for (int i = 0; i < static_cast<int>(browsedFiles_.size()); ++i) {
        const auto& bf = browsedFiles_[i];
        browseTable_->setItem(i, 0, new QTableWidgetItem(bf.folder));
        browseTable_->setItem(i, 1, new QTableWidgetItem(bf.filename));
        auto* qItem = new QTableWidgetItem(formatHitQuality(bf.ext, bf.bitDepth, bf.sampleRate, bf.bitrate));
        qItem->setFont(makeMonoFont(11, false));
        browseTable_->setItem(i, 2, qItem);
        auto* sItem = new QTableWidgetItem(formatBytes(bf.sizeBytes));
        sItem->setFont(makeMonoFont(11, false));
        browseTable_->setItem(i, 3, sItem);
    }
}

void SoulseekWidget::handleBridgeLine(const QByteArray& line) {
    if (line.isEmpty()) return;
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const auto o = doc.object();
    const QString ev = o["event"].toString();

    if (ev == "ready") {
        bridgeReady_ = true;
        // Flush any commands queued while QProcess/Python was initializing (e.g. first-click Connect).
        while (!pendingCmds_.isEmpty()) {
            const QByteArray cmd = pendingCmds_.takeFirst();
            if (bridge_ && bridge_->state() == QProcess::Running) {
                bridge_->write(cmd + "\n");
            }
        }
        return;
    }
    if (ev == "error") {
        noticeLabel_->setText(o["message"].toString());
        return;
    }
    if (ev == "status") {
        connected_ = o["connected"].toBool();
        username_ = o["username"].toString();
        statusLabel_->setText(connected_
            ? QString("Connected as %1").arg(username_)
            : o["message"].toString("Disconnected"));
        connectBtn_->setCustomText(connected_ ? "Disconnect" : "Connect");
        return;
    }
    if (ev == "search_result") {
        if (allHits_.size() >= 1500) return;
        SearchHit h;
        h.user = o["user"].toString();
        h.virtualPath = o["virtual_path"].toString();
        h.filename = o["filename"].toString();
        h.ext = o["ext"].toString().toLower();
        h.sizeBytes = static_cast<int64_t>(o["size"].toDouble(0));
        h.bitrate = o["bitrate"].toInt(0);
        h.bitDepth = o["bit_depth"].toInt(0);
        h.sampleRate = o["sample_rate"].toInt(0);
        h.queueLen = o["queue_len"].toInt(0);
        h.speed = o["speed"].toInt(0);
        h.freeSlot = o["free_slot"].toBool(false);
        allHits_.push_back(std::move(h));
        if (allHits_.size() <= 40) applyFilterAndPopulate();
        else if (searchDebounceTimer_ && !searchDebounceTimer_->isActive()) searchDebounceTimer_->start();
        return;
    }
    auto upsertTransfer = [](std::vector<TransferRow>& list, const QJsonObject& obj) {
        const QString user = obj["user"].toString();
        const QString vpath = obj["virtual_path"].toString();
        const QString key = user + "|" + vpath;
        for (auto& tr : list) {
            if (tr.key == key) {
                tr.status = obj["status"].toString();
                tr.current = static_cast<int64_t>(obj["current"].toDouble(0));
                tr.total = static_cast<int64_t>(obj["total"].toDouble(0));
                tr.speed = obj["speed"].toInt(0);
                return;
            }
        }
        TransferRow tr;
        tr.key = key;
        tr.filename = obj["filename"].toString();
        tr.user = user;
        tr.virtualPath = vpath;
        tr.status = obj["status"].toString();
        tr.current = static_cast<int64_t>(obj["current"].toDouble(0));
        tr.total = static_cast<int64_t>(obj["total"].toDouble(0));
        tr.speed = obj["speed"].toInt(0);
        list.push_back(std::move(tr));
    };
    if (ev == "download_update") {
        upsertTransfer(downloads_, o);
        updateTransferTable(downloadsTable_, downloads_);
        return;
    }
    if (ev == "upload_update") {
        upsertTransfer(uploads_, o);
        updateTransferTable(uploadsTable_, uploads_);
        return;
    }
    if (ev == "download_finished") {
        const QString lp = o["local_path"].toString();
        if (!lp.isEmpty() && QFileInfo::exists(lp)) {
            noticeLabel_->setText(QString("Downloaded & imported: %1").arg(o["filename"].toString()));
            emit fileDownloaded(lp);
        }
        return;
    }
    if (ev == "wishes") {
        wishList_->clear();
        for (const auto& v : o["items"].toArray()) wishList_->addItem(v.toString());
        return;
    }
    if (ev == "shares") {
        shares_.clear();
        for (const auto& v : o["folders"].toArray()) {
            const auto fo = v.toObject();
            shares_.push_back({fo["virtual_name"].toString(), fo["path"].toString(), fo["scope"].toString()});
        }
        updateSharesTable();
        return;
    }
    if (ev == "user_shares") {
        browsedUser_ = o["user"].toString();
        browsedFiles_.clear();
        for (const auto& v : o["files"].toArray()) {
            const auto fo = v.toObject();
            browsedFiles_.push_back({
                fo["virtual_path"].toString(),
                fo["folder"].toString(),
                fo["filename"].toString(),
                fo["ext"].toString().toLower(),
                static_cast<int64_t>(fo["size"].toDouble(0)),
                fo["bitrate"].toInt(0),
                fo["bit_depth"].toInt(0),
                fo["sample_rate"].toInt(0)
            });
        }
        browseStatusLabel_->setText(QString("%1 — %2 audio file(s)").arg(browsedUser_).arg(browsedFiles_.size()));
        updateBrowseTable();
        return;
    }
}

} // namespace harmonious::ui
