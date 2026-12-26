#include "SftpWindow.h"
#include "core/AppSettings.h"
#include "core/LocalFileClient.h"
#include "core/SafeFileName.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCloseEvent>
#include <QColor>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include <utility>

namespace {
QToolButton* makeSftpBtn(const QString& icon, const QString& tip, QWidget* parent)
{
    auto* btn = new QToolButton(parent);
    btn->setIcon(QIcon(icon));
    btn->setIconSize(QSize(14, 14));
    btn->setToolTip(tip);
    btn->setAutoRaise(true);
    btn->setFocusPolicy(Qt::TabFocus);
    btn->setObjectName(QStringLiteral("navIconBtn"));
    btn->setCursor(Qt::PointingHandCursor);
    btn->setFixedSize(26, 24);
    return btn;
}

QString formatSize(quint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024ull * 1024) {
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    }
    if (bytes < 1024ull * 1024 * 1024) {
        return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
    }
    return QStringLiteral("%1 GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

bool isDotfile(const QString& name)
{
    return name.startsWith(QLatin1Char('.')) && name != QLatin1String(".") && name != QLatin1String("..");
}
constexpr int kIsDirRole = Qt::UserRole;
constexpr int kIsParentRole = Qt::UserRole + 2;
constexpr int kLinkToDirRole = Qt::UserRole + 3;
const QChar kQueueSep(0x1E);

/** Real folders and links to folders; only the former may be removed as a folder. */
bool opensAsDir(const QTableWidgetItem* item)
{
    return item->data(kIsDirRole).toBool() || item->data(kLinkToDirRole).toBool();
}

/**
 * Stop a worker thread. If it is stuck in a network call, let it finish on its own:
 * destroying a running QThread aborts the application.
 * @return false when the thread is still running.
 */
bool retireThread(QThread* thread)
{
    thread->quit();
    if (thread->wait(3000)) {
        delete thread;
        return true;
    }
    thread->setParent(nullptr);
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    if (thread->isFinished()) {
        thread->deleteLater();
    }
    return false;
}
}

QIcon SftpWindow::iconForEntry(const SftpEntry& entry)
{
    if (entry.isLink && !entry.linkToDir) {
        return QIcon(QStringLiteral(":/icons/filetypes/file-link.svg"));
    }
    if (entry.isDir) {
        return QIcon(QStringLiteral(":/icons/filetypes/folder.svg"));
    }

    const QString ext = QFileInfo(entry.name).suffix().toLower();
    static const QStringList imageExt = {
        QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("gif"),
        QStringLiteral("webp"), QStringLiteral("bmp"), QStringLiteral("svg"), QStringLiteral("ico"),
        QStringLiteral("tif"), QStringLiteral("tiff")};
    static const QStringList archiveExt = {
        QStringLiteral("zip"), QStringLiteral("tar"), QStringLiteral("gz"), QStringLiteral("tgz"),
        QStringLiteral("bz2"), QStringLiteral("xz"), QStringLiteral("7z"), QStringLiteral("rar"),
        QStringLiteral("deb"), QStringLiteral("rpm")};
    static const QStringList audioExt = {
        QStringLiteral("mp3"), QStringLiteral("wav"), QStringLiteral("flac"), QStringLiteral("ogg"),
        QStringLiteral("m4a"), QStringLiteral("aac"), QStringLiteral("wma")};
    static const QStringList videoExt = {
        QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("avi"), QStringLiteral("mov"),
        QStringLiteral("webm"), QStringLiteral("wmv"), QStringLiteral("m4v")};
    static const QStringList codeExt = {
        QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"), QStringLiteral("cxx"),
        QStringLiteral("h"), QStringLiteral("hpp"), QStringLiteral("hh"), QStringLiteral("cs"),
        QStringLiteral("java"), QStringLiteral("js"), QStringLiteral("jsx"), QStringLiteral("ts"),
        QStringLiteral("tsx"), QStringLiteral("py"), QStringLiteral("rb"), QStringLiteral("go"),
        QStringLiteral("rs"), QStringLiteral("php"), QStringLiteral("sh"), QStringLiteral("bash"),
        QStringLiteral("zsh"), QStringLiteral("ps1"), QStringLiteral("sql"), QStringLiteral("json"),
        QStringLiteral("yml"), QStringLiteral("yaml"), QStringLiteral("toml"), QStringLiteral("xml"),
        QStringLiteral("html"), QStringLiteral("htm"), QStringLiteral("css"), QStringLiteral("scss"),
        QStringLiteral("vue"), QStringLiteral("swift"), QStringLiteral("kt"), QStringLiteral("kts"),
        QStringLiteral("cmake"), QStringLiteral("makefile")};
    static const QStringList textExt = {
        QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("markdown"), QStringLiteral("log"),
        QStringLiteral("csv"), QStringLiteral("tsv"), QStringLiteral("ini"), QStringLiteral("conf"),
        QStringLiteral("cfg"), QStringLiteral("env"), QStringLiteral("rst")};

    if (imageExt.contains(ext)) {
        return QIcon(QStringLiteral(":/icons/filetypes/file-image.svg"));
    }
    if (archiveExt.contains(ext)) {
        return QIcon(QStringLiteral(":/icons/filetypes/file-archive.svg"));
    }
    if (audioExt.contains(ext)) {
        return QIcon(QStringLiteral(":/icons/filetypes/file-audio.svg"));
    }
    if (videoExt.contains(ext)) {
        return QIcon(QStringLiteral(":/icons/filetypes/file-video.svg"));
    }
    if (codeExt.contains(ext)) {
        return QIcon(QStringLiteral(":/icons/filetypes/file-code.svg"));
    }
    if (textExt.contains(ext)) {
        return QIcon(QStringLiteral(":/icons/filetypes/file-text.svg"));
    }
    return QIcon(QStringLiteral(":/icons/filetypes/file.svg"));
}

SftpWindow::SftpWindow(const QString& sessionId, const SessionProfile& profile, QWidget* parent)
    : QWidget(parent)
    , m_sessionId(sessionId)
    , m_profile(profile)
    , m_local(profile.isLocalFiles())
{
    setObjectName(QStringLiteral("sftpWindow"));
    m_hideDotfiles = AppSettings::hideDotfiles();
    // When embedded in a split pane, stay a child widget (no OS window).
    if (!parent) {
        setWindowTitle(m_local ? profile.displayTitle()
                               : QStringLiteral("sftp · %1").arg(profile.displayTitle()));
        setWindowIcon(QIcon(QStringLiteral(":/icons/folder.svg")));
        resize(780, 520);
        setMinimumSize(520, 360);
        setAttribute(Qt::WA_DeleteOnClose);
    } else {
        setMinimumSize(240, 160);
    }

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* nav = new QWidget(this);
    nav->setObjectName(QStringLiteral("sessionNav"));
    nav->setFixedHeight(28);
    auto* navLay = new QHBoxLayout(nav);
    navLay->setContentsMargins(6, 2, 6, 2);
    navLay->setSpacing(4);

    m_title = new QLabel(m_local ? profile.displayTitle()
                                 : QStringLiteral("sftp · %1").arg(profile.displayTitle()), nav);
    m_title->setObjectName(QStringLiteral("statusLabel"));

    m_upBtn = makeSftpBtn(QStringLiteral(":/icons/up.svg"), QStringLiteral("parent directory"), nav);
    m_refreshBtn = makeSftpBtn(QStringLiteral(":/icons/refresh.svg"), QStringLiteral("refresh"), nav);
    m_uploadBtn = makeSftpBtn(QStringLiteral(":/icons/upload.svg"), QStringLiteral("upload files"), nav);
    m_downloadBtn = makeSftpBtn(QStringLiteral(":/icons/download.svg"), QStringLiteral("download selected"), nav);
    m_mkdirBtn = makeSftpBtn(QStringLiteral(":/icons/folder.svg"), QStringLiteral("new folder"), nav);
    m_deleteBtn = makeSftpBtn(QStringLiteral(":/icons/close.svg"), QStringLiteral("delete selected"), nav);
    m_dotfilesBtn = makeSftpBtn(QStringLiteral(":/icons/filetypes/eye-off.svg"),
                                QStringLiteral("toggle hidden (dot) files"), nav);
    m_dotfilesBtn->setCheckable(true);

    navLay->addWidget(m_title, 1);
    if (m_local) {
        m_uploadBtn->setToolTip(QStringLiteral("copy files into this folder"));
        m_downloadBtn->setToolTip(QStringLiteral("copy selected to another folder"));
        m_deleteBtn->setToolTip(QStringLiteral("move selected to trash"));
    }
    navLay->addWidget(m_upBtn);
    navLay->addWidget(m_refreshBtn);
    navLay->addWidget(m_uploadBtn);
    navLay->addWidget(m_downloadBtn);
    navLay->addWidget(m_mkdirBtn);
    navLay->addWidget(m_deleteBtn);
    navLay->addWidget(m_dotfilesBtn);

    auto* pathBar = new QWidget(this);
    pathBar->setObjectName(QStringLiteral("sftpPathBar"));
    auto* pathLay = new QHBoxLayout(pathBar);
    pathLay->setContentsMargins(8, 6, 8, 6);
    pathLay->setSpacing(6);
    auto* pathLab = new QLabel(QStringLiteral("path"), pathBar);
    pathLab->setObjectName(QStringLiteral("fieldLabel"));
    m_pathEdit = new QLineEdit(pathBar);
    m_pathEdit->setObjectName(QStringLiteral("dashSearch"));
    pathLay->addWidget(pathLab);
    pathLay->addWidget(m_pathEdit, 1);
    if (m_local) {
        auto* browse = new QPushButton(QStringLiteral("Browse…"), pathBar);
        browse->setObjectName(QStringLiteral("dashButton"));
        browse->setToolTip(QStringLiteral("open another folder"));
        connect(browse, &QPushButton::clicked, this, &SftpWindow::chooseFolder);
        pathLay->addWidget(browse);
    }

    m_table = new QTableWidget(0, 3, this);
    m_table->setObjectName(QStringLiteral("dashTable"));
    m_table->setHorizontalHeaderLabels(
        {QStringLiteral("name"), QStringLiteral("size"), QStringLiteral("type")});
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(26);
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setShowGrid(false);
    m_table->setFocusPolicy(Qt::StrongFocus);
    m_table->setAlternatingRowColors(false);
    m_table->setIconSize(QSize(16, 16));

    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("sftpProgress"));
    m_progress->setTextVisible(true);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setFixedHeight(14);
    m_progress->hide();

    m_cancelBtn = new QToolButton(this);
    m_cancelBtn->setObjectName(QStringLiteral("sftpCancel"));
    m_cancelBtn->setText(QStringLiteral("cancel"));
    m_cancelBtn->setToolTip(QStringLiteral("cancel active uploads/downloads"));
    m_cancelBtn->setFocusPolicy(Qt::TabFocus);
    m_cancelBtn->hide();

    auto* transferRow = new QWidget(this);
    auto* transferLay = new QHBoxLayout(transferRow);
    transferLay->setContentsMargins(0, 0, 0, 0);
    transferLay->setSpacing(4);
    transferLay->addWidget(m_progress, 1);
    transferLay->addWidget(m_cancelBtn);

    m_status = new QLabel(QStringLiteral("connecting…"), this);
    m_status->setObjectName(QStringLiteral("dashHint"));
    m_status->setContentsMargins(8, 4, 8, 6);

    root->addWidget(nav);
    root->addWidget(pathBar);
    root->addWidget(m_table, 1);
    root->addWidget(transferRow);
    root->addWidget(m_status);

    connect(m_cancelBtn, &QToolButton::clicked, this, &SftpWindow::cancelTransfers);

    applyAppSettings();
    syncDotfilesToggle();

    // Accept file drops from the OS and from another SFTP pane anywhere over the view.
    setAcceptDrops(true);
    m_table->setAcceptDrops(true);
    m_table->viewport()->setAcceptDrops(true);
    m_table->viewport()->installEventFilter(this);
    m_table->installEventFilter(this);

    m_thread = new QThread(this);
    m_client = makeClient();
    m_client->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_client, &QObject::deleteLater);

    connect(m_client, &SftpClient::connected, this, [this](const QString& home) {
        m_cwd = home;
        m_pathEdit->setText(home);
        setBrowseBusy(false);
        ensureTransferClient();
        refresh();
    });
    connect(m_client, &SftpClient::disconnected, this, [this]() {
        m_status->setText(QStringLiteral("disconnected"));
        setBrowseBusy(false);
        m_transferReady = false;
        updateTransferButtons();
    });
    connect(m_client, &SftpClient::directoryListed, this,
            [this](const QString& path, const QVector<SftpEntry>& entries) {
                m_cwd = path;
                m_pathEdit->setText(path);
                if (m_local) {
                    m_profile.host = path; // a duplicated view opens the same folder
                }
                m_entries = entries;
                populateTable();
                setBrowseBusy(false);
            });
    connect(m_client, &SftpClient::statusChanged, this, [this](const QString& s) {
        // Prefer transfer status while a transfer is active.
        if (!m_transferInFlight) {
            m_status->setText(s);
        }
    });
    connect(m_client, &SftpClient::errorOccurred, this, [this](const QString& e) {
        m_status->setText(e);
        setBrowseBusy(false);
        QMessageBox::warning(this, dialogTitle(), e);
    });
    connect(m_client, &SftpClient::operationFinished, this, [this](bool ok, const QString& msg) {
        if (m_pendingDeletes > 0) {
            if (!ok) {
                m_deleteErrors.push_back(msg);
            }
            if (--m_pendingDeletes > 0) {
                return;
            }
            setBrowseBusy(false);
            const QStringList errors = m_deleteErrors;
            m_deleteErrors.clear();
            refresh();
            if (!errors.isEmpty()) {
                QString text = errors.mid(0, 10).join(QLatin1Char('\n'));
                if (errors.size() > 10) {
                    text += QStringLiteral("\n… and %1 more").arg(errors.size() - 10);
                }
                QMessageBox::warning(this, dialogTitle(), text);
            }
            return;
        }
        // If the renamed file is being auto-edited, keep tracking it under the new path.
        if (!m_renameFrom.isEmpty()) {
            if (ok && m_editedFiles.contains(m_renameFrom)) {
                EditedRemoteFile moved = m_editedFiles.take(m_renameFrom);
                moved.remotePath = m_renameTo;
                m_editedFiles.insert(m_renameTo, moved);
            }
            m_renameFrom.clear();
            m_renameTo.clear();
        }
        setBrowseBusy(false);
        m_status->setText(msg);
        if (ok) {
            refresh();
        } else {
            QMessageBox::warning(this, dialogTitle(), msg);
        }
    });
    connect(m_client, &SftpClient::debugLog, this, [this](const QString& line) {
        emit debugLog(line);
        if (!m_transferInFlight) {
            m_status->setText(line);
        }
    });

    connect(m_upBtn, &QToolButton::clicked, this, &SftpWindow::goUp);
    connect(m_refreshBtn, &QToolButton::clicked, this, &SftpWindow::refresh);
    connect(m_uploadBtn, &QToolButton::clicked, this, &SftpWindow::uploadFiles);
    connect(m_downloadBtn, &QToolButton::clicked, this, &SftpWindow::downloadSelected);
    connect(m_mkdirBtn, &QToolButton::clicked, this, &SftpWindow::createFolder);
    connect(m_deleteBtn, &QToolButton::clicked, this, &SftpWindow::deleteSelected);
    connect(m_dotfilesBtn, &QToolButton::toggled, this, [this](bool checked) {
        // checked == showing hidden files
        setHideDotfiles(!checked);
    });
    connect(m_pathEdit, &QLineEdit::returnPressed, this, [this]() {
        if (m_browseBusy) {
            return;
        }
        setBrowseBusy(true);
        QMetaObject::invokeMethod(m_client, "listDirectory", Qt::QueuedConnection,
                                  Q_ARG(QString, m_pathEdit->text().trimmed().replace(QLatin1Char('\\'), QLatin1Char('/'))));
    });
    // Covers both Enter and double click; handling cellDoubleClicked too would run it twice.
    connect(m_table, &QTableWidget::itemActivated, this, [this](QTableWidgetItem*) {
        openOrEditSelected();
    });
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table, &QTableWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { showContextMenu(m_table->viewport()->mapToGlobal(pos)); });

    m_fileWatcher = new QFileSystemWatcher(this);
    connect(m_fileWatcher, &QFileSystemWatcher::fileChanged, this,
            [this](const QString& localPath) {
                // Editors write in several steps or replace the file; wait for it to settle.
                Q_UNUSED(localPath)
                QTimer::singleShot(500, this, &SftpWindow::checkEditedFiles);
            });
    m_syncTimer = new QTimer(this);
    m_syncTimer->setInterval(15 * 1000);
    m_syncTimer->start();
    connect(m_syncTimer, &QTimer::timeout, this, [this]() { checkEditedFiles(); });

    m_thread->start();
    setBrowseBusy(true);
    QMetaObject::invokeMethod(m_client, "connectHost", Qt::QueuedConnection,
                              Q_ARG(SessionProfile, m_profile));
}

SftpWindow::~SftpWindow()
{
    cleanupXfer();
    if (m_syncTimer) {
        m_syncTimer->stop();
    }
    QStringList unsaved;
    for (const EditedRemoteFile& file : std::as_const(m_editedFiles)) {
        const QFileInfo local(file.localPath);
        const bool uploading = !m_pendingEditUploads.isEmpty()
            && m_pendingEditUploads.first() == file.remotePath;
        if (local.exists() && (uploading || local.lastModified() != file.lastModified)) {
            unsaved.push_back(QDir::toNativeSeparators(file.localPath));
            continue; // the only copy of the user's changes
        }
        discardEditedCopy(file);
    }
    m_editedFiles.clear();
    if (!unsaved.isEmpty()) {
        auto* box = new QMessageBox(QMessageBox::Warning, QStringLiteral("sftp"),
                                    QStringLiteral("These edited files were not uploaded before the "
                                                   "SFTP view closed. Your changes are kept here:\n\n%1")
                                        .arg(unsaved.join(QLatin1Char('\n'))),
                                    QMessageBox::Ok);
        box->setTextInteractionFlags(Qt::TextSelectableByMouse);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->show();
    }
    for (SftpClient* client : {m_transferClient, m_client}) {
        if (client) {
            disconnect(client, nullptr, this, nullptr);
            client->requestClose();
            QMetaObject::invokeMethod(client, "disconnectHost", Qt::QueuedConnection);
        }
    }
    for (QThread* thread : {m_transferThread, m_thread}) {
        if (thread) {
            retireThread(thread);
        }
    }
}

SftpClient* SftpWindow::makeClient() const
{
    return m_local ? new LocalFileClient : new SftpClient;
}

QString SftpWindow::dialogTitle() const
{
    return m_local ? QStringLiteral("local files") : QStringLiteral("sftp");
}

void SftpWindow::chooseFolder()
{
    if (m_browseBusy) {
        return;
    }
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Open folder"), m_cwd);
    if (dir.isEmpty() || m_browseBusy) {
        return;
    }
    setBrowseBusy(true);
    QMetaObject::invokeMethod(m_client, "listDirectory", Qt::QueuedConnection, Q_ARG(QString, dir));
}

QStringList SftpWindow::confirmReplace(const QStringList& names, const QString& localDir)
{
    const QDir dir(LocalFileClient::resolve(localDir));
    QStringList fresh;
    QStringList existing;
    for (const QString& name : names) {
        (QFileInfo::exists(dir.filePath(name)) ? existing : fresh).push_back(name);
    }
    if (existing.isEmpty()
        || QMessageBox::question(this, dialogTitle(),
                                 QStringLiteral("Replace %1 existing item(s) in %2?\n%3")
                                     .arg(QString::number(existing.size()),
                                          QDir::toNativeSeparators(dir.path()),
                                          existing.mid(0, 10).join(QLatin1Char('\n'))))
            == QMessageBox::Yes) {
        return names;
    }
    return fresh;
}

void SftpWindow::closeEvent(QCloseEvent* event)
{
    emit windowClosed(m_sessionId);
    QWidget::closeEvent(event);
}

void SftpWindow::setBrowseBusy(bool busy)
{
    m_browseBusy = busy;
    // Keep the table enabled so the user can scroll while listing/transferring.
    m_upBtn->setEnabled(!busy);
    m_refreshBtn->setEnabled(!busy);
    m_mkdirBtn->setEnabled(!busy);
    m_deleteBtn->setEnabled(!busy);
    m_dotfilesBtn->setEnabled(!busy);
    m_pathEdit->setEnabled(!busy);
    updateTransferButtons();
}

void SftpWindow::updateTransferButtons()
{
    m_uploadBtn->setEnabled(m_transferReady);
    m_downloadBtn->setEnabled(m_transferReady);
}

void SftpWindow::resetTransferSpeed()
{
    m_speedTimer.invalidate();
    m_speedLastBytes = 0;
    m_speedLastMs = 0;
    m_speedMBps = 0.0;
}

void SftpWindow::updateTransferProgressUi(const QString& label, qint64 done, qint64 total)
{
    m_progress->show();
    m_cancelBtn->show();

    if (!m_speedTimer.isValid()) {
        m_speedTimer.start();
        m_speedLastBytes = done;
        m_speedLastMs = 0;
        m_speedMBps = 0.0;
    } else {
        const qint64 ms = m_speedTimer.elapsed();
        if (ms - m_speedLastMs >= 200) {
            const double dt = (ms - m_speedLastMs) / 1000.0;
            if (dt > 0.0 && done >= m_speedLastBytes) {
                m_speedMBps = ((done - m_speedLastBytes) / (1024.0 * 1024.0)) / dt;
            }
            m_speedLastBytes = done;
            m_speedLastMs = ms;
        }
    }

    QString speedText;
    if (m_speedMBps >= 0.1) {
        speedText = QStringLiteral("%1 MB/s").arg(m_speedMBps, 0, 'f', 1);
    } else if (m_speedTimer.elapsed() > 200) {
        const double kbps = m_speedMBps * 1024.0;
        speedText = QStringLiteral("%1 KB/s").arg(kbps, 0, 'f', 0);
    } else {
        speedText = QStringLiteral("…");
    }

    const quint64 fileIndex = qMin(m_doneItems + 1, qMax<quint64>(m_queuedItems, 1));
    const quint64 fileTotal = qMax<quint64>(m_queuedItems, 1);
    const QString countText = QStringLiteral("%1/%2").arg(fileIndex).arg(fileTotal);

    QString shortLabel = label;
    const int slash = shortLabel.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0 && slash + 1 < shortLabel.size()) {
        shortLabel = shortLabel.mid(slash + 1);
    }

    if (total > 0) {
        m_progress->setRange(0, 100);
        m_progress->setValue(static_cast<int>((done * 100) / total));
        m_progress->setFormat(
            QStringLiteral("%1 · %2 · %3 · %p%").arg(shortLabel, speedText, countText));
    } else {
        m_progress->setRange(0, 0);
        m_progress->setFormat(
            QStringLiteral("%1 · %2 · %3").arg(shortLabel, speedText, countText));
    }
    m_status->setText(
        QStringLiteral("%1 · %2 · file %3").arg(shortLabel, speedText, countText));
}

void SftpWindow::ensureTransferClient()
{
    if (m_transferClient) {
        if (!m_transferReady) {
            QMetaObject::invokeMethod(m_transferClient, "connectHost", Qt::QueuedConnection,
                                      Q_ARG(SessionProfile, m_profile));
        }
        return;
    }

    m_transferThread = new QThread(this);
    m_transferClient = makeClient();
    m_transferClient->moveToThread(m_transferThread);
    connect(m_transferThread, &QThread::finished, m_transferClient, &QObject::deleteLater);

    connect(m_transferClient, &SftpClient::connected, this, [this](const QString&) {
        m_transferReady = true;
        updateTransferButtons();
        if (AppSettings::sftpVerboseLogging()) {
            QMetaObject::invokeMethod(m_transferClient, "setVerboseEnabled", Qt::QueuedConnection,
                                      Q_ARG(bool, true));
        }
        emit debugLog(QStringLiteral("sftp: transfer worker ready"));
    });
    connect(m_transferClient, &SftpClient::disconnected, this, [this]() {
        m_transferReady = false;
        updateTransferButtons();
    });
    connect(m_transferClient, &SftpClient::errorOccurred, this, [this](const QString& e) {
        m_transferReady = false;
        updateTransferButtons();
        m_status->setText(QStringLiteral("transfer session: %1").arg(e));
        emit debugLog(QStringLiteral("sftp transfer error: %1").arg(e));
    });
    connect(m_transferClient, &SftpClient::statusChanged, this, [this](const QString& s) {
        if (m_transferInFlight) {
            m_status->setText(s);
        }
    });
    connect(m_transferClient, &SftpClient::debugLog, this, [this](const QString& line) {
        emit debugLog(line);
    });
    connect(m_transferClient, &SftpClient::transferProgress, this,
            [this](const QString& label, qint64 done, qint64 total) {
                updateTransferProgressUi(label, done, total);
            });
    connect(m_transferClient, &SftpClient::transferFinished, this,
            [this](bool ok, const QString& msg) {
                // Edit download / auto-upload completions take priority over the queue.
                if (m_pendingEditDownload) {
                    m_transferInFlight = false;
                    resetProgressUi();
                    const QString remote = m_pendingEditRemote;
                    const QString local = m_pendingEditLocal;
                    m_pendingEditDownload = false;
                    m_pendingEditRemote.clear();
                    m_pendingEditLocal.clear();
                    const bool cancelled = m_cancelling;
                    m_cancelling = false;
                    if (cancelled && !ok) {
                        QDir(QFileInfo(local).absolutePath()).removeRecursively();
                        m_status->setText(QStringLiteral("transfers cancelled"));
                    } else {
                        onDownloadedForEdit(ok, msg, remote, local);
                    }
                    pumpQueue(); // items added while the download was running
                    return;
                }
                if (!m_pendingEditUploads.isEmpty()) {
                    m_transferInFlight = false;
                    m_cancelling = false;
                    resetProgressUi();
                    const QString remote = m_pendingEditUploads.takeFirst();
                    onEditedFileUploaded(ok, msg, remote);
                    pumpQueue();
                    return;
                }

                m_transferInFlight = false;
                const bool wasCancelling = m_cancelling;
                m_cancelling = false;
                m_cancelBtn->hide();
                resetTransferSpeed();
                if (ok) {
                    ++m_doneItems;
                }
                if (m_transferQueue.isEmpty()) {
                    m_progress->hide();
                    m_progress->setRange(0, 100);
                    m_progress->setValue(0);
                    updateTransferButtons();
                    if (wasCancelling) {
                        m_status->setText(QStringLiteral("transfers cancelled"));
                    } else if (!ok) {
                        m_status->setText(msg);
                        if (!wasCancelling
                            && !msg.startsWith(QStringLiteral("cancelled"), Qt::CaseInsensitive)) {
                            QMessageBox::warning(this, dialogTitle(), msg);
                        }
                    } else if (m_queuedItems > 1) {
                        m_status->setText(QStringLiteral("%1/%2 transferred")
                                              .arg(m_doneItems)
                                              .arg(m_queuedItems));
                    } else {
                        m_status->setText(msg);
                    }
                    refresh();
                    m_doneItems = 0;
                    m_queuedItems = 0;
                    m_queueSummary.clear();
                } else if (wasCancelling) {
                    m_progress->hide();
                    m_progress->setRange(0, 100);
                    m_progress->setValue(0);
                    m_transferQueue.clear();
                    m_doneItems = 0;
                    m_queuedItems = 0;
                    m_queueSummary.clear();
                    m_status->setText(QStringLiteral("transfers cancelled"));
                    updateTransferButtons();
                    refresh();
                } else {
                    if (!ok && !wasCancelling
                        && !msg.startsWith(QStringLiteral("cancelled"), Qt::CaseInsensitive)) {
                        m_status->setText(msg);
                        QMessageBox::warning(this, dialogTitle(), msg);
                    }
                    pumpQueue();
                }
            });

    m_transferThread->start();
    QMetaObject::invokeMethod(m_transferClient, "connectHost", Qt::QueuedConnection,
                              Q_ARG(SessionProfile, m_profile));
}

void SftpWindow::syncDotfilesToggle()
{
    // Button checked = showing hidden files.
    const bool showing = !m_hideDotfiles;
    m_dotfilesBtn->blockSignals(true);
    m_dotfilesBtn->setChecked(showing);
    m_dotfilesBtn->setIcon(QIcon(showing ? QStringLiteral(":/icons/filetypes/eye.svg")
                                         : QStringLiteral(":/icons/filetypes/eye-off.svg")));
    m_dotfilesBtn->setToolTip(showing ? QStringLiteral("hide dotfiles")
                                      : QStringLiteral("show dotfiles"));
    m_dotfilesBtn->blockSignals(false);
}

void SftpWindow::applyAppSettings()
{
    const bool hide = AppSettings::hideDotfiles();
    const bool compact = AppSettings::sftpCompactView();
    m_table->setColumnHidden(2, compact);
    m_table->verticalHeader()->setDefaultSectionSize(compact ? 22 : 26);
    if (m_hideDotfiles != hide) {
        m_hideDotfiles = hide;
        syncDotfilesToggle();
        if (!m_entries.isEmpty()) {
            populateTable();
        }
    } else {
        syncDotfilesToggle();
    }
    if (m_client) {
        const bool verbose = AppSettings::sftpVerboseLogging();
        QMetaObject::invokeMethod(m_client, "setVerboseEnabled", Qt::QueuedConnection,
                                  Q_ARG(bool, verbose));
    }
    if (m_transferClient) {
        const bool verbose = AppSettings::sftpVerboseLogging();
        QMetaObject::invokeMethod(m_transferClient, "setVerboseEnabled", Qt::QueuedConnection,
                                  Q_ARG(bool, verbose));
    }
}

void SftpWindow::setHideDotfiles(bool hide)
{
    if (m_hideDotfiles == hide) {
        syncDotfilesToggle();
        return;
    }
    m_hideDotfiles = hide;
    QSettings s;
    s.setValue(QLatin1String(AppSettings::kHideDotfiles), m_hideDotfiles);
    syncDotfilesToggle();
    populateTable();
}

void SftpWindow::populateTable()
{
    m_table->setRowCount(0);
    int hidden = 0;

    // Parent directory entry (../) unless already at filesystem root.
    const bool atRoot = m_cwd.isEmpty() || m_cwd == QLatin1String("/");
    if (!atRoot) {
        m_table->insertRow(0);
        auto* nameItem = new QTableWidgetItem(QIcon(QStringLiteral(":/icons/filetypes/folder.svg")),
                                              QStringLiteral(".."));
        nameItem->setData(Qt::UserRole, true);       // isDir
        nameItem->setData(Qt::UserRole + 1, false);  // isLink
        nameItem->setData(Qt::UserRole + 2, true);   // isParent
        nameItem->setForeground(QColor(0x9a, 0x9a, 0x9a));
        auto* sizeItem = new QTableWidgetItem(QStringLiteral("—"));
        sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        auto* typeItem = new QTableWidgetItem(QStringLiteral("parent directory"));
        typeItem->setForeground(QColor(0x8a, 0x8a, 0x8a));
        m_table->setItem(0, 0, nameItem);
        m_table->setItem(0, 1, sizeItem);
        m_table->setItem(0, 2, typeItem);
    }

    for (const SftpEntry& e : m_entries) {
        if (e.name == QLatin1String(".") || e.name == QLatin1String("..")) {
            continue;
        }
        if (m_hideDotfiles && (e.hidden || isDotfile(e.name))) {
            ++hidden;
            continue;
        }
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        auto* nameItem = new QTableWidgetItem(iconForEntry(e), e.name);
        nameItem->setData(Qt::UserRole, e.isDir);
        nameItem->setData(Qt::UserRole + 1, e.isLink);
        nameItem->setData(kIsParentRole, false);
        nameItem->setData(kLinkToDirRole, e.linkToDir);
        if (e.isDir) {
            nameItem->setForeground(QColor(0x9a, 0x9a, 0x9a));
        }
        auto* sizeItem = new QTableWidgetItem(e.isDir ? QStringLiteral("—") : formatSize(e.size));
        sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        auto* typeItem = new QTableWidgetItem(e.longName);
        typeItem->setForeground(QColor(0x8a, 0x8a, 0x8a));
        m_table->setItem(row, 0, nameItem);
        m_table->setItem(row, 1, sizeItem);
        m_table->setItem(row, 2, typeItem);
    }

    const int listed = m_table->rowCount() - (atRoot ? 0 : 1);
    if (hidden > 0 && m_hideDotfiles) {
        m_status->setText(QStringLiteral("%1 items · %2 hidden").arg(listed).arg(hidden));
    } else {
        m_status->setText(QStringLiteral("%1 items").arg(listed));
    }
}

QString SftpWindow::joinRemote(const QString& name) const
{
    if (m_cwd.endsWith(QLatin1Char('/'))) { // "/", or "C:/" on this computer
        return m_cwd + name;
    }
    return m_cwd + QLatin1Char('/') + name;
}

QString SftpWindow::parentPath(const QString& path) const
{
    if (m_local) {
        return LocalFileClient::parentPath(path);
    }
    QString p = path;
    if (p.size() > 1 && p.endsWith(QLatin1Char('/'))) {
        p.chop(1);
    }
    const int slash = p.lastIndexOf(QLatin1Char('/'));
    if (slash <= 0) {
        return QStringLiteral("/");
    }
    return p.left(slash);
}

void SftpWindow::refresh()
{
    if (m_browseBusy && m_cwd.isEmpty()) {
        return;
    }
    setBrowseBusy(true);
    QMetaObject::invokeMethod(m_client, "listDirectory", Qt::QueuedConnection,
                              Q_ARG(QString, m_cwd.isEmpty() ? m_pathEdit->text() : m_cwd));
}

void SftpWindow::goUp()
{
    if (m_browseBusy) {
        return;
    }
    setBrowseBusy(true);
    QMetaObject::invokeMethod(m_client, "listDirectory", Qt::QueuedConnection,
                              Q_ARG(QString, parentPath(m_cwd)));
}

void SftpWindow::openOrEditSelected()
{
    if (m_browseBusy) {
        return;
    }
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        return;
    }
    const int row = rows.first().row();
    auto* item = itemAtRow(row);
    if (!item) {
        return;
    }
    if (item->data(Qt::UserRole + 2).toBool()) { // parent ".."
        goUp();
        return;
    }
    if (opensAsDir(item)) {
        setBrowseBusy(true);
        QMetaObject::invokeMethod(m_client, "listDirectory", Qt::QueuedConnection,
                                  Q_ARG(QString, joinRemote(item->text())));
    } else {
        editRemoteFile(joinRemote(item->text()), item->text());
    }
}

void SftpWindow::downloadSelected()
{
    if (!m_transferReady) {
        m_status->setText(QStringLiteral("transfer session not ready yet"));
        return;
    }
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        m_status->setText(QStringLiteral("select a file to download"));
        return;
    }

    QStringList files;
    for (const QModelIndex& idx : rows) {
        auto* item = m_table->item(idx.row(), 0);
        if (!item) {
            continue;
        }
        if (item->data(Qt::UserRole + 2).toBool()) {
            continue; // skip parent ".."
        }
        if (opensAsDir(item) && !m_local) {
            continue; // skip dirs for now
        }
        files.push_back(item->text());
    }
    if (files.isEmpty()) {
        m_status->setText(QStringLiteral("select one or more files (not folders)"));
        return;
    }

    if (m_local) {
        const QString destDir = QFileDialog::getExistingDirectory(this, QStringLiteral("Copy to"));
        if (!destDir.isEmpty()) {
            QStringList paths;
            for (const QString& name : std::as_const(files)) {
                paths.push_back(LocalFileClient::resolve(joinRemote(name)));
            }
            uploadLocalPathsTo(paths, destDir);
        }
        return;
    }

    const QString remoteDir = joinRemote(QString()); // ends with '/'
    const QString destDir = QFileDialog::getExistingDirectory(this, QStringLiteral("Download to"));
    if (destDir.isEmpty()) {
        return;
    }

    // Names come from the server: some cannot exist here, others could leave the folder.
    QStringList invalid;
    QStringList existing;
    for (const QString& f : std::as_const(files)) {
        if (!isSafeLocalFileName(f)) {
            invalid.push_back(f);
        } else if (QFileInfo::exists(destDir + QLatin1Char('/') + f)) {
            existing.push_back(f);
        }
    }
    if (!invalid.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Download"),
                             QStringLiteral("These names are not valid on this system and will be skipped:\n%1")
                                 .arg(invalid.mid(0, 10).join(QLatin1Char('\n'))));
        for (const QString& f : std::as_const(invalid)) {
            files.removeAll(f);
        }
    }
    if (!existing.isEmpty()
        && QMessageBox::question(this, QStringLiteral("Download"),
                                 QStringLiteral("Replace %1 existing file(s)?\n%2")
                                     .arg(existing.size())
                                     .arg(existing.mid(0, 10).join(QLatin1Char('\n'))))
            != QMessageBox::Yes) {
        for (const QString& f : std::as_const(existing)) {
            files.removeAll(f);
        }
    }
    if (files.isEmpty()) {
        return;
    }

    const bool starting = !m_transferInFlight && m_transferQueue.isEmpty();
    if (starting) {
        m_doneItems = 0;
        m_queuedItems = 0;
    }
    for (const QString& f : std::as_const(files)) {
        ++m_queuedItems;
        m_transferQueue.push_back(QStringLiteral("dl:") + remoteDir + f + kQueueSep + destDir
                                  + QLatin1Char('/') + f);
    }
    m_progress->show();
    m_cancelBtn->show();
    if (!m_transferInFlight) {
        pumpQueue();
    }
}

void SftpWindow::uploadFiles()
{
    if (!m_transferReady) {
        m_status->setText(QStringLiteral("transfer session not ready yet"));
        return;
    }
    QStringList paths = QFileDialog::getOpenFileNames(this, QStringLiteral("Upload files"));
    if (paths.isEmpty()) {
        // Allow selecting a whole folder too.
        const QString folder = QFileDialog::getExistingDirectory(
            this, QStringLiteral("Upload folder"));
        if (folder.isEmpty()) {
            return;
        }
        paths = {folder};
    }
    uploadLocalPaths(paths);
}

void SftpWindow::uploadLocalPaths(const QStringList& paths)
{
    uploadLocalPathsTo(paths, m_cwd);
}

void SftpWindow::uploadLocalPathsTo(const QStringList& requested, const QString& remoteDir)
{
    QStringList paths = requested;
    if (m_local && m_transferReady) {
        QStringList names;
        for (const QString& path : requested) {
            names.push_back(QFileInfo(path).fileName());
        }
        const QStringList allowed = confirmReplace(names, remoteDir.isEmpty() ? m_cwd : remoteDir);
        paths.removeIf([&allowed](const QString& path) {
            return !allowed.contains(QFileInfo(path).fileName());
        });
    }
    if (!m_transferReady || paths.isEmpty()) {
        if (!m_transferReady) {
            m_status->setText(QStringLiteral("transfer session not ready yet"));
        }
        return;
    }

    const QString targetDir = remoteDir.isEmpty() ? m_cwd : remoteDir;
    const bool starting = !m_transferInFlight && m_transferQueue.isEmpty();
    if (starting) {
        m_doneItems = 0;
        m_queuedItems = 0;
    }
    for (const QString& p : paths) {
        if (!QFileInfo::exists(p)) {
            continue;
        }
        ++m_queuedItems;
        m_transferQueue.push_back(QStringLiteral("uu:") + p + kQueueSep + targetDir);
    }
    if (m_transferQueue.isEmpty() && starting) {
        return;
    }

    m_progress->show();
    m_cancelBtn->show();
    if (!m_transferInFlight) {
        pumpQueue();
    }
}

void SftpWindow::cancelTransfers()
{
    m_transferQueue.clear();
    m_doneItems = 0;
    m_queuedItems = 0;
    resetTransferSpeed();
    if (!m_transferInFlight && !m_xfer) {
        // Nothing will report back, so there is nothing to wait for.
        resetProgressUi();
        m_status->setText(QStringLiteral("transfers cancelled"));
        return;
    }
    m_cancelling = true;
    m_status->setText(QStringLiteral("cancelling…"));

    if (m_xfer) {
        m_xfer->requestCancel();
    }
    if (m_transferClient) {
        m_transferClient->requestCancelTransfer();
    }

    emit debugLog(QStringLiteral("cancelTransfers: requested cancel for active transfers"));
}

void SftpWindow::pumpQueue()
{
    if (!m_transferClient || m_transferInFlight || m_transferQueue.isEmpty()) {
        return;
    }
    const QString item = m_transferQueue.takeFirst();
    resetTransferSpeed();

    if (item.startsWith(QLatin1String("dl:"))) {
        const int sep = item.indexOf(kQueueSep, 3);
        const QString remote = item.mid(3, sep - 3);
        const QString local = item.mid(sep + 1);
        m_transferInFlight = true;
        m_progress->show();
        m_cancelBtn->show();
        updateTransferProgressUi(remote, 0, 0);
        QMetaObject::invokeMethod(m_transferClient, "downloadFile", Qt::QueuedConnection,
                                  Q_ARG(QString, remote), Q_ARG(QString, local));
        return;
    }

    const int sep = item.indexOf(kQueueSep, 3);
    const QString path = item.mid(3, sep - 3);
    const QString dir = item.mid(sep + 1);
    m_transferInFlight = true;
    m_progress->show();
    m_cancelBtn->show();
    updateTransferProgressUi(QFileInfo(path).fileName(), 0, 0);
    QMetaObject::invokeMethod(m_transferClient, "uploadPath", Qt::QueuedConnection,
                              Q_ARG(QString, path), Q_ARG(QString, dir));
}

void SftpWindow::createFolder()
{
    if (m_browseBusy) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("New folder"),
                                               QStringLiteral("Folder name:"), QLineEdit::Normal,
                                               QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    setBrowseBusy(true);
    QMetaObject::invokeMethod(m_client, "makeDirectory", Qt::QueuedConnection,
                              Q_ARG(QString, joinRemote(name.trimmed())));
}

void SftpWindow::deleteSelected()
{
    if (m_browseBusy) {
        return;
    }
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        return;
    }
    QVector<QPair<QString, bool>> targets; // remote path, is folder
    QStringList names;
    for (const QModelIndex& idx : rows) {
        auto* item = itemAtRow(idx.row());
        if (!item || item->data(kIsParentRole).toBool()) {
            continue;
        }
        names.push_back(item->text());
        targets.push_back({joinRemote(item->text()), item->data(kIsDirRole).toBool()});
    }
    if (targets.isEmpty()) {
        m_status->setText(QStringLiteral("cannot delete parent directory"));
        return;
    }
    const QString verb = m_local ? QStringLiteral("Move to trash:") : QStringLiteral("Delete");
    QString question;
    if (targets.size() == 1) {
        question = QStringLiteral("%1 %2 “%3”?")
                       .arg(verb, targets.first().second ? QStringLiteral("folder") : QStringLiteral("file"),
                            names.first());
    } else {
        question = QStringLiteral("%1 %2 items?\n%3")
                       .arg(verb, QString::number(targets.size()),
                            names.mid(0, 10).join(QLatin1Char('\n')));
        if (names.size() > 10) {
            question += QStringLiteral("\n… and %1 more").arg(names.size() - 10);
        }
    }
    if (QMessageBox::question(this, QStringLiteral("Delete"), question) != QMessageBox::Yes
        || m_browseBusy) {
        return;
    }
    setBrowseBusy(true);
    m_deleteErrors.clear();
    m_pendingDeletes = int(targets.size());
    for (const auto& target : std::as_const(targets)) {
        QMetaObject::invokeMethod(m_client, "removePath", Qt::QueuedConnection,
                                  Q_ARG(QString, target.first), Q_ARG(bool, target.second));
    }
}

QTableWidgetItem* SftpWindow::itemAtRow(int row) const
{
    if (row < 0 || row >= m_table->rowCount()) {
        return nullptr;
    }
    return m_table->item(row, 0);
}

void SftpWindow::showContextMenu(const QPoint& globalPos)
{
    const int row = m_table->rowAt(m_table->viewport()->mapFromGlobal(globalPos).y());
    if (row < 0) {
        return;
    }
    auto* item = itemAtRow(row);
    if (!item) {
        return;
    }
    if (!item->isSelected()) {
        m_table->selectRow(row); // otherwise keep a multi-selection
    }
    const bool isParent = item->data(Qt::UserRole + 2).toBool();
    const bool isDir = opensAsDir(item);
    // By name, not row: the listing may be refreshed while the menu is open.
    const QString name = item->text();
    const QString remote = joinRemote(name);

    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("sftpContextMenu"));
    if (!isParent) {
        if (isDir) {
            auto* open = menu->addAction(QStringLiteral("Open"));
            connect(open, &QAction::triggered, this, [this, remote]() {
                if (m_browseBusy) {
                    return;
                }
                setBrowseBusy(true);
                QMetaObject::invokeMethod(m_client, "listDirectory", Qt::QueuedConnection,
                                          Q_ARG(QString, remote));
            });
        } else {
            auto* view = menu->addAction(QStringLiteral("Open / View"));
            connect(view, &QAction::triggered, this, [this, remote, name]() {
                editRemoteFile(remote, name);
            });
        }
        auto* download = menu->addAction(m_local ? QStringLiteral("Copy to…")
                                                 : QStringLiteral("Download"));
        connect(download, &QAction::triggered, this, &SftpWindow::downloadSelected);

        menu->addSeparator();

        auto* rename = menu->addAction(QStringLiteral("Rename"));
        connect(rename, &QAction::triggered, this, &SftpWindow::renameSelected);

        auto* del = menu->addAction(m_local ? QStringLiteral("Move to trash")
                                            : QStringLiteral("Delete"));
        connect(del, &QAction::triggered, this, &SftpWindow::deleteSelected);
    }
    const bool hasAction = !menu->isEmpty();
    if (hasAction) {
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(globalPos);
    } else {
        delete menu;
    }
}

void SftpWindow::renameSelected()
{
    if (m_browseBusy) {
        return;
    }
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        return;
    }
    auto* item = itemAtRow(rows.first().row());
    if (!item || item->data(Qt::UserRole + 2).toBool()) {
        m_status->setText(QStringLiteral("cannot rename parent directory"));
        return;
    }
    const QString oldName = item->text();
    bool ok = false;
    const QString newName =
        QInputDialog::getText(this, QStringLiteral("Rename"), QStringLiteral("New name:"),
                              QLineEdit::Normal, oldName, &ok);
    if (!ok || newName.trimmed().isEmpty() || newName.trimmed() == oldName) {
        return;
    }
    if (m_browseBusy) {
        return;
    }
    m_renameFrom = joinRemote(oldName);
    m_renameTo = joinRemote(newName.trimmed());
    setBrowseBusy(true);
    QMetaObject::invokeMethod(m_client, "renamePath", Qt::QueuedConnection,
                              Q_ARG(QString, m_renameFrom), Q_ARG(QString, m_renameTo));
}

void SftpWindow::editRemoteFile(const QString& remotePath, const QString& fileName)
{
    if (m_local) {
        const QString path = LocalFileClient::resolve(remotePath);
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
            m_status->setText(QStringLiteral("no application can open %1").arg(fileName));
        }
        return;
    }
    if (!m_transferReady) {
        m_status->setText(QStringLiteral("transfer session not ready yet"));
        return;
    }
    if (m_transferInFlight || !m_transferQueue.isEmpty()) {
        m_status->setText(QStringLiteral("wait for transfers to finish before editing"));
        return;
    }
    if (m_editedFiles.contains(remotePath)) {
        // Already open for editing — re-open the local copy.
        const EditedRemoteFile e = m_editedFiles.value(remotePath);
        if (QFileInfo::exists(e.localPath)) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(e.localPath));
            m_status->setText(QStringLiteral("re-opened %1 (auto-sync active)").arg(remotePath));
            return;
        }
        stopWatchingEditedFile(remotePath); // local copy deleted: fetch it again
    }

    // One folder per file: equal names from different directories or servers must not
    // share a local copy.
    const QString tempDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation)
        + QStringLiteral("/clientosh-edit-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!QDir().mkpath(tempDir)) {
        m_status->setText(QStringLiteral("cannot create temporary folder"));
        return;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(tempDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                       | QFileDevice::ExeOwner);
#endif
    QString localName = fileName;
    if (!isSafeLocalFileName(localName)) {
        for (QChar& ch : localName) {
            if (ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char(':')
                || ch.isNull()) {
                ch = QLatin1Char('_');
            }
        }
        localName.prepend(QStringLiteral("file-"));
    }
    const QString localPath = tempDir + QLatin1Char('/') + localName;

    m_status->setText(QStringLiteral("downloading %1 for editing…").arg(remotePath));
    m_pendingEditDownload = true;
    m_pendingEditRemote = remotePath;
    m_pendingEditLocal = localPath;
    m_queuedItems = 1;
    m_doneItems = 0;
    m_transferInFlight = true;
    m_progress->show();
    m_cancelBtn->show();
    resetTransferSpeed();
    updateTransferProgressUi(remotePath, 0, 0);
    QMetaObject::invokeMethod(m_transferClient, "downloadFile", Qt::QueuedConnection,
                              Q_ARG(QString, remotePath), Q_ARG(QString, localPath));
}

void SftpWindow::onDownloadedForEdit(bool ok, const QString& message, const QString& remotePath,
                                     const QString& localPath)
{
    // The edit itself counted as one item; the rest are transfers queued meanwhile.
    m_doneItems = 0;
    m_queuedItems = quint64(m_transferQueue.size());
    if (!ok) {
        QDir(QFileInfo(localPath).absolutePath()).removeRecursively();
        m_status->setText(message);
        QMessageBox::warning(this, dialogTitle(), message);
        return;
    }
    QFileInfo fi(localPath);
    if (!fi.exists() || fi.isDir()) {
        m_status->setText(QStringLiteral("edit download produced no file: %1").arg(localPath));
        return;
    }

    EditedRemoteFile e;
    e.remotePath = remotePath;
    e.localPath = localPath;
    e.lastModified = fi.lastModified();
    m_editedFiles.insert(remotePath, e);

    if (!m_fileWatcher->files().contains(localPath)) {
        m_fileWatcher->addPath(localPath);
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(localPath));
    m_status->setText(QStringLiteral("now editing %1 (changes auto-upload)").arg(remotePath));
    emit debugLog(QStringLiteral("edit: opened '%1' via '%2'").arg(remotePath, localPath));
}

void SftpWindow::checkEditedFiles()
{
    // Editors that save by replacing the file make the watcher drop it; watch it again.
    const QStringList watched = m_fileWatcher->files();
    for (const EditedRemoteFile& file : std::as_const(m_editedFiles)) {
        if (!watched.contains(file.localPath) && QFileInfo::exists(file.localPath)) {
            m_fileWatcher->addPath(file.localPath);
        }
    }
    if (m_editedFiles.isEmpty() || !m_transferReady || m_transferInFlight
        || !m_transferQueue.isEmpty()) {
        return;
    }
    for (auto it = m_editedFiles.constBegin(); it != m_editedFiles.constEnd(); ++it) {
        const QString remotePath = it.key();
        const EditedRemoteFile& e = it.value();
        QFileInfo fi(e.localPath);
        if (!fi.exists()) {
            continue; // often just an editor in the middle of replacing the file
        }
        const QDateTime mtime = fi.lastModified();
        if (mtime == e.lastModified) {
            continue;
        }
        m_uploadingMtime = mtime; // becomes lastModified once the upload has succeeded
        const QString localPath = e.localPath;
        m_pendingEditUploads.push_back(remotePath);
        m_transferInFlight = true;
        QMetaObject::invokeMethod(m_transferClient, "uploadFile", Qt::QueuedConnection,
                                  Q_ARG(QString, localPath), Q_ARG(QString, remotePath));
        emit debugLog(QStringLiteral("edit: auto-uploading changed '%1'").arg(remotePath));
        m_status->setText(QStringLiteral("auto-uploading %1…").arg(remotePath));
        // One auto-upload at a time on the transfer worker.
        break;
    }
}

void SftpWindow::onEditedFileUploaded(bool ok, const QString& message, const QString& remotePath)
{
    if (ok) {
        const auto it = m_editedFiles.find(remotePath);
        if (it != m_editedFiles.end()) {
            it->lastModified = m_uploadingMtime;
        }
        emit debugLog(QStringLiteral("edit: auto-upload complete '%1'").arg(remotePath));
        m_status->setText(QStringLiteral("auto-uploaded %1").arg(remotePath));
    } else {
        emit debugLog(QStringLiteral("edit: auto-upload FAILED '%1': %2").arg(remotePath, message));
        m_status->setText(QStringLiteral("auto-upload failed %1: %2").arg(remotePath, message));
    }
}

void SftpWindow::discardEditedCopy(const EditedRemoteFile& file)
{
    if (m_fileWatcher && m_fileWatcher->files().contains(file.localPath)) {
        m_fileWatcher->removePath(file.localPath);
    }
    // Each copy has its own temporary folder, see editRemoteFile().
    QFile::remove(file.localPath);
    QDir().rmdir(QFileInfo(file.localPath).absolutePath());
}

void SftpWindow::resetProgressUi()
{
    m_progress->hide();
    m_cancelBtn->hide();
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    resetTransferSpeed();
}

void SftpWindow::stopWatchingEditedFile(const QString& remotePath)
{
    const auto it = m_editedFiles.constFind(remotePath);
    if (it != m_editedFiles.constEnd()) {
        if (m_fileWatcher && m_fileWatcher->files().contains(it->localPath)) {
            m_fileWatcher->removePath(it->localPath);
        }
        m_editedFiles.erase(m_editedFiles.find(remotePath));
    }
}

bool SftpWindow::eventFilter(QObject* watched, QEvent* event)
{
    const bool isTableViewport = (watched == m_table->viewport());
    const bool isTable = (watched == m_table);
    if (!isTableViewport && !isTable) {
        return QWidget::eventFilter(watched, event);
    }
    if (isTable && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Backspace) {
            goUp();
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton) {
            m_dragStartPos = me->pos();
            if (isTableViewport) {
                // Record only if press is on a valid selectable row.
                if (QTableWidgetItem* it = m_table->itemAt(me->pos())) {
                    it = m_table->item(it->row(), 0);
                    m_dragPressValid = it && !it->data(kIsParentRole).toBool();
                } else {
                    m_dragPressValid = false;
                }
            } else {
                m_dragPressValid = true;
            }
        }
    } else if (event->type() == QEvent::MouseMove) {
        if (m_dragPressValid && !m_browseBusy && !m_xfer) {
            auto* me = static_cast<QMouseEvent*>(event);
            if ((me->buttons() & Qt::LeftButton)
                && (me->pos() - m_dragStartPos).manhattanLength() >= QApplication::startDragDistance()) {
                const auto rows = m_table->selectionModel()->selectedRows();
                if (!rows.isEmpty()) {
                    startDragWithSelection();
                    m_dragPressValid = false;
                }
            }
        }
    } else if (event->type() == QEvent::MouseButtonRelease) {
        m_dragPressValid = false;
    }
    return QWidget::eventFilter(watched, event);
}

void SftpWindow::startDragWithSelection()
{
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        return;
    }
    QJsonArray arr;
    QList<QUrl> urls;
    for (const QModelIndex& idx : rows) {
        auto* item = m_table->item(idx.row(), 0);
        if (!item) {
            continue;
        }
        if (item->data(Qt::UserRole + 2).toBool()) {
            continue; // parent ".."
        }
        const QString name = item->text();
        QJsonObject o;
        o.insert(QStringLiteral("name"), name);
        o.insert(QStringLiteral("remote"), joinRemote(name));
        o.insert(QStringLiteral("isDir"), opensAsDir(item));
        arr.append(o);
        urls.push_back(QUrl::fromLocalFile(LocalFileClient::resolve(joinRemote(name))));
    }
    if (arr.isEmpty()) {
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("cwd"), m_cwd);
    payload.insert(QStringLiteral("entries"), arr);
    // Do not embed credentials — they are resolved on drop from the source
    // SftpWindow's in-memory SessionProfile. Keep only a lightweight marker so
    // the drop target can look up the source pane by pointer stored in drag.
    const QByteArray data = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(kSftpMime), data);
    // Attach the source pane as QObject pointer in mime via property — not via
    // serialized bytes, so it never leaves this process.
    mime->setProperty("clientoshSourcePane", QVariant::fromValue<QObject*>(const_cast<SftpWindow*>(this)));

    if (m_local) {
        mime->setUrls(urls); // local files can be dropped into other applications too
    }

    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setHotSpot(QPoint(8, 8));
    drag->exec(Qt::CopyAction, Qt::CopyAction);
}

QString SftpWindow::dropDirForPos(const QPoint& windowPos) const
{
    QWidget* vp = m_table->viewport();
    const QPoint vpPos = vp->mapFrom(const_cast<SftpWindow*>(this), windowPos);
    if (vp->rect().contains(vpPos)) {
        if (QTableWidgetItem* it = m_table->itemAt(vpPos)) {
            // Any column counts, but only the first one carries the entry's data.
            it = m_table->item(it->row(), 0);
            if (it && opensAsDir(it) && !it->data(Qt::UserRole + 2).toBool()) {
                return joinRemote(it->text());
            }
        }
    }
    return m_cwd;
}

void SftpWindow::startCrossTransfer(const QVector<SftpCrossEntry>& entries,
                                    SessionProfile sourceProfile,
                                    const QString& destDir)
{
    if (entries.isEmpty() || m_xfer) {
        return;
    }
    cleanupXfer();
    m_xferStagingRoot = QStandardPaths::writableLocation(QStandardPaths::TempLocation)
        + QStringLiteral("/clientosh-xfer-") + QUuid::createUuid().toString(QUuid::WithoutBraces);

    m_xferThread = new QThread(this);
    m_xfer = new SftpCrossTransfer;
    m_xfer->moveToThread(m_xferThread);
    connect(m_xferThread, &QThread::finished, m_xfer, &QObject::deleteLater);

    connect(m_xfer, &SftpCrossTransfer::progress, this,
            [this](const QString& label, qint64 done, qint64 total) {
                m_progress->show();
                m_cancelBtn->show();
                if (total > 0) {
                    m_progress->setRange(0, 100);
                    m_progress->setValue(static_cast<int>((done * 100) / total));
                    m_progress->setFormat(QStringLiteral("%1 · %p%").arg(label));
                } else {
                    m_progress->setRange(0, 0);
                    m_progress->setFormat(label);
                }
            });
    connect(m_xfer, &SftpCrossTransfer::fileStarted, this, [this](const QString& n) {
        m_status->setText(QStringLiteral("transferring %1…").arg(n));
    });
    connect(m_xfer, &SftpCrossTransfer::debugLog, this, [this](const QString& line) {
        emit debugLog(line);
        m_status->setText(line);
    });
    connect(m_xfer, &SftpCrossTransfer::finished, this, [this](bool ok, const QString& msg) {
        const bool wasCancelling = m_cancelling
            || msg.startsWith(QStringLiteral("cancelled"), Qt::CaseInsensitive);
        m_cancelling = false;
        cleanupXfer();
        if (!m_transferInFlight) {
            resetProgressUi();
        }
        setBrowseBusy(false);
        m_status->setText(wasCancelling ? QStringLiteral("transfers cancelled") : msg);
        if (!ok && !wasCancelling) {
            QMessageBox::warning(this, QStringLiteral("transfer"), msg);
        }
        refresh();
    });

    setBrowseBusy(true);
    m_progress->show();
    m_cancelBtn->show();
    m_progress->setRange(0, 0);
    m_progress->setFormat(QStringLiteral("starting…"));
    m_status->setText(QStringLiteral("starting transfer…"));

    m_xferThread->start();
    // Capture by value — sourceProfile/destDir/entries live on the caller's stack.
    const SessionProfile src = sourceProfile;
    const SessionProfile dst = m_profile;
    const QString staging = m_xferStagingRoot;
    const QVector<SftpCrossEntry> ents = entries;
    QMetaObject::invokeMethod(
        m_xfer, "startTransfer", Qt::QueuedConnection, Q_ARG(SessionProfile, src),
        Q_ARG(QVector<SftpCrossEntry>, ents), Q_ARG(SessionProfile, dst), Q_ARG(QString, destDir),
        Q_ARG(QString, staging));
}

void SftpWindow::cleanupXfer()
{
    if (m_xfer) {
        m_xfer->requestCancel();
    }
    if (m_xferThread) {
        disconnect(m_xfer, nullptr, this, nullptr);
        const QString staging = m_xferStagingRoot;
        connect(m_xferThread, &QThread::finished, [staging]() {
            if (!staging.isEmpty()) {
                QDir(staging).removeRecursively();
            }
        });
        const bool stopped = retireThread(m_xferThread);
        m_xferThread = nullptr;
        m_xfer = nullptr;
        if (!stopped) {
            m_xferStagingRoot.clear(); // still in use; removed when the thread ends
        }
    }
    if (!m_xferStagingRoot.isEmpty()) {
        QDir d(m_xferStagingRoot);
        if (d.exists()) {
            d.removeRecursively();
        }
        m_xferStagingRoot.clear();
    }
}

void SftpWindow::dragEnterEvent(QDragEnterEvent* event)
{
    const QMimeData* md = event->mimeData();
    if (md->hasFormat(QString::fromLatin1(kSftpMime)) || md->hasUrls()) {
        event->acceptProposedAction();
        return;
    }
    QWidget::dragEnterEvent(event);
}

void SftpWindow::dragMoveEvent(QDragMoveEvent* event)
{
    const QMimeData* md = event->mimeData();
    if (md->hasFormat(QString::fromLatin1(kSftpMime)) || md->hasUrls()) {
        event->acceptProposedAction();
        return;
    }
    QWidget::dragMoveEvent(event);
}

void SftpWindow::dropEvent(QDropEvent* event)
{
    if (m_browseBusy || m_xfer) {
        event->ignore();
        return;
    }
    const QMimeData* md = event->mimeData();
    QString dropDir = dropDirForPos(event->position().toPoint());
    if (m_local) {
        dropDir = LocalFileClient::resolve(dropDir);
        if (LocalFileClient::isDriveList(dropDir)) {
            m_status->setText(QStringLiteral("open a drive or folder first"));
            event->ignore();
            return;
        }
    }

    if (md->hasFormat(QString::fromLatin1(kSftpMime))) {
        // Credentials are NOT serialized in QMimeData; we stored the source
        // pane pointer as a mime property (internal only, never leaves process).
        QObject* srcObj = md->property("clientoshSourcePane").value<QObject*>();
        auto* srcPane = qobject_cast<SftpWindow*>(srcObj);
        if (!srcPane) {
            // Fallback: if property was lost (e.g. cross-app attempt), reject.
            event->ignore();
            return;
        }
        if (srcPane == this) {
            // Self-drop is a move within the same remote FS — ignore; user
            // can use rename instead. Prevents pointless download+upload.
            event->ignore();
            return;
        }
        const SessionProfile src = srcPane->profile();
        const QByteArray raw = md->data(QString::fromLatin1(kSftpMime));
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (!doc.isObject()) {
            event->ignore();
            return;
        }
        const QJsonObject obj = doc.object();
        const QJsonArray arr = obj.value(QStringLiteral("entries")).toArray();
        if (arr.isEmpty()) {
            event->ignore();
            return;
        }

        QVector<SftpCrossEntry> entries;
        entries.reserve(arr.size());
        for (const QJsonValue& v : arr) {
            const QJsonObject o = v.toObject();
            SftpCrossEntry e;
            e.remotePath = o.value(QStringLiteral("remote")).toString();
            e.name = o.value(QStringLiteral("name")).toString();
            e.isDir = o.value(QStringLiteral("isDir")).toBool(false);
            if (e.remotePath.isEmpty() || e.name.isEmpty()) {
                continue;
            }
            if (e.name == QStringLiteral("..")) {
                continue;
            }
            entries.push_back(e);
        }
        if (entries.isEmpty()) {
            event->ignore();
            return;
        }
        if (src.isLocalFiles()) {
            QStringList paths;
            for (const SftpCrossEntry& e : std::as_const(entries)) {
                paths.push_back(LocalFileClient::resolve(e.remotePath));
            }
            event->acceptProposedAction();
            // Not from inside the drag: this may ask before replacing files.
            QTimer::singleShot(0, this, [this, paths, dropDir]() {
                uploadLocalPathsTo(paths, dropDir);
            });
            return;
        }
        if (src.host.trimmed().isEmpty() || src.user.trimmed().isEmpty()) {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
        if (!m_local) {
            startCrossTransfer(entries, src, dropDir);
            return;
        }
        QTimer::singleShot(0, this, [this, entries, src, dropDir]() mutable {
            QStringList names;
            for (const SftpCrossEntry& e : std::as_const(entries)) {
                names.push_back(e.name);
            }
            const QStringList allowed = confirmReplace(names, dropDir);
            entries.removeIf([&allowed](const SftpCrossEntry& e) {
                return !allowed.contains(e.name);
            });
            if (!m_browseBusy) {
                startCrossTransfer(entries, src, dropDir);
            }
        });
        return;
    }

    if (!md->hasUrls()) {
        QWidget::dropEvent(event);
        return;
    }

    QStringList locals;
    for (const QUrl& url : md->urls()) {
        if (url.isLocalFile()) {
            locals.push_back(url.toLocalFile());
        }
    }
    if (locals.isEmpty()) {
        return;
    }
    event->acceptProposedAction();
    QTimer::singleShot(0, this, [this, locals, dropDir]() { uploadLocalPathsTo(locals, dropDir); });
}
