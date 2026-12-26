#pragma once

#include "core/SessionProfile.h"
#include "core/SftpClient.h"
#include "core/SftpCrossTransfer.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QStringList>
#include <QWidget>
#include <QVector>

class QLabel;
class QLineEdit;
class QToolButton;
class QTableWidget;
class QTableWidgetItem;
class QProgressBar;
class QThread;
class QPushButton;
class QDropEvent;
class QDragEnterEvent;
class QDragMoveEvent;
class QMenu;
class QFileSystemWatcher;
class QTimer;
class QModelIndex;
class QPoint;
class QAction;

struct EditedRemoteFile {
    QString remotePath; // absolute remote path on the SFTP server
    QString localPath;  // local temp copy being (possibly) edited by the OS app
    QDateTime lastModified;
};

/** File manager for a server over SFTP or, with a LocalFiles profile, for this computer. */
class SftpWindow : public QWidget
{
    Q_OBJECT

public:
    explicit SftpWindow(const QString& sessionId,
                        const SessionProfile& profile,
                        QWidget* parent = nullptr);
    ~SftpWindow() override;

    QString sessionId() const { return m_sessionId; }
    const SessionProfile& profile() const { return m_profile; }
    void applyAppSettings();

signals:
    void windowClosed(const QString& sessionId);
    void debugLog(const QString& message);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void refresh();
    void goUp();
    void downloadSelected();
    void uploadFiles();
    void cancelTransfers();
    void uploadLocalPaths(const QStringList& paths);
    void uploadLocalPathsTo(const QStringList& paths, const QString& remoteDir);
    void createFolder();
    /** Local files only: pick the folder to show in the system dialog. */
    void chooseFolder();
    /** Asks before local entries are replaced. @return the names that may be written. */
    QStringList confirmReplace(const QStringList& names, const QString& localDir);
    SftpClient* makeClient() const;
    QString dialogTitle() const;
    void deleteSelected();
    void renameSelected();
    void showContextMenu(const QPoint& globalPos);
    void openOrEditSelected();
    void editRemoteFile(const QString& remotePath, const QString& fileName);
    void onDownloadedForEdit(bool ok, const QString& message, const QString& remotePath,
                             const QString& localPath);
    void onEditedFileUploaded(bool ok, const QString& message, const QString& remotePath);
    void checkEditedFiles();
    void stopWatchingEditedFile(const QString& remotePath);
    /** Lock only browse/nav actions (listing, mkdir, …). Table stays scrollable. */
    void setBrowseBusy(bool busy);
    void updateTransferButtons();
    void updateTransferProgressUi(const QString& label, qint64 done, qint64 total);
    void resetTransferSpeed();
    void populateTable();
    void setHideDotfiles(bool hide);
    void syncDotfilesToggle();
    void pumpQueue();
    void ensureTransferClient();
    QString joinRemote(const QString& name) const;
    QString parentPath(const QString& path) const;
    QTableWidgetItem* itemAtRow(int row) const;
    static QIcon iconForEntry(const SftpEntry& entry);

    QString m_sessionId;
    SessionProfile m_profile;
    const bool m_local; // shows a folder of this computer instead of a server
    QString m_cwd;
    QVector<SftpEntry> m_entries;
    bool m_hideDotfiles = true;

    QThread* m_thread = nullptr;
    SftpClient* m_client = nullptr;
    /** Separate SSH/SFTP session so transfers do not block directory listing. */
    QThread* m_transferThread = nullptr;
    SftpClient* m_transferClient = nullptr;
    bool m_transferReady = false;

    QLabel* m_title = nullptr;
    QLineEdit* m_pathEdit = nullptr;
    QToolButton* m_upBtn = nullptr;
    QToolButton* m_refreshBtn = nullptr;
    QToolButton* m_uploadBtn = nullptr;
    QToolButton* m_downloadBtn = nullptr;
    QToolButton* m_mkdirBtn = nullptr;
    QToolButton* m_deleteBtn = nullptr;
    QToolButton* m_dotfilesBtn = nullptr;
    QTableWidget* m_table = nullptr;
    QProgressBar* m_progress = nullptr;
    QToolButton* m_cancelBtn = nullptr;
    QLabel* m_status = nullptr;

    bool m_browseBusy = false;
    int m_pendingDeletes = 0; // removePath calls still running
    QStringList m_deleteErrors;
    QString m_renameFrom; // edited file whose rename has not been confirmed yet
    QString m_renameTo;
    bool m_cancelling = false;

    QStringList m_transferQueue;
    bool m_transferInFlight = false;
    quint64 m_queuedItems = 0;
    quint64 m_doneItems = 0;
    QString m_queueSummary;
    QElapsedTimer m_speedTimer;
    qint64 m_speedLastBytes = 0;
    qint64 m_speedLastMs = 0;
    double m_speedMBps = 0.0;

    QFileSystemWatcher* m_fileWatcher = nullptr;
    QTimer* m_syncTimer = nullptr;
    QHash<QString, EditedRemoteFile> m_editedFiles;
    QDateTime m_uploadingMtime; // timestamp of the local copy being auto-uploaded

    // When a transferFinished lands, route it according to what it was for.
    // transferFinished carries only (ok, message) — no path — so we remember
    // the context (edit-download vs auto-upload of a specific remote) here.
    bool m_pendingEditDownload = false;
    QString m_pendingEditRemote;
    QString m_pendingEditLocal;
    QStringList m_pendingEditUploads; // remotes pending an auto-upload completion

    // Drag-out and inter-SFTP transfer via staging.
    // Intra-process SFTP-to-SFTP drag uses a custom internal MIME rather than
    // putting host/password into QMimeData (which would leak to other apps).
    static constexpr const char* kSftpMime = "application/x-clientosh-sftp-internal";
    QPoint m_dragStartPos;
    bool m_dragPressValid = false;
    QThread* m_xferThread = nullptr;
    SftpCrossTransfer* m_xfer = nullptr;
    QString m_xferStagingRoot;
    void startDragWithSelection();
    void startCrossTransfer(const QVector<SftpCrossEntry>& entries,
                            SessionProfile sourceProfile,
                            const QString& destDir);
    void cleanupXfer();
    void resetProgressUi();
    void discardEditedCopy(const EditedRemoteFile& file);
    QString dropDirForPos(const QPoint& windowPos) const;
};
