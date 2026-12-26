#pragma once

#include "SessionProfile.h"
#include "NetworkProxyManager.h"

#include <QAtomicInteger>
#include <QObject>
#include <QString>
#include <QVector>
#include <QMetaType>

struct SftpEntry {
    QString name;
    quint64 size = 0;
    bool isDir = false;
    bool isLink = false;
    bool linkToDir = false; // symlink whose target is a directory
    bool hidden = false;    // hidden by a file attribute rather than by its name
    QString longName; // permissions-ish display
};

Q_DECLARE_METATYPE(SftpEntry)
Q_DECLARE_METATYPE(QVector<SftpEntry>)

class SftpClient : public QObject
{
    Q_OBJECT

public:
    explicit SftpClient(QObject* parent = nullptr);
    ~SftpClient() override;

public slots:
    virtual void connectHost(const SessionProfile& profile);
    virtual void disconnectHost();
    virtual void listDirectory(const QString& path);
    virtual void downloadFile(const QString& remotePath, const QString& localPath);
    virtual void uploadFile(const QString& localPath, const QString& remotePath);
    virtual void uploadPath(const QString& localPath, const QString& remotePath);
    virtual void makeDirectory(const QString& path);
    virtual void removePath(const QString& path, bool isDir);
    virtual void renamePath(const QString& from, const QString& to);
    void setVerboseEnabled(bool enabled);
    /** Thread-safe — may be called from the UI thread during an active transfer. */
    void requestCancelTransfer();
    /** The owner is going away: also stop waiting for a host key answer. Thread-safe. */
    void requestClose();
    void cancelTransfer();

signals:
    void connected(const QString& homePath);
    void disconnected();
    void directoryListed(const QString& path, const QVector<SftpEntry>& entries);
    void transferProgress(const QString& label, qint64 done, qint64 total);
    void transferFinished(bool ok, const QString& message);
    void operationFinished(bool ok, const QString& message);
    void errorOccurred(const QString& message);
    void statusChanged(const QString& status);
    void debugLog(const QString& message);

protected:
    bool isCancelled() const { return m_cancelRequested.loadRelaxed(); }
    /** Forget an earlier cancel request, unless the owner is already going away. */
    void beginTransfer() { m_cancelRequested.storeRelaxed(m_closing.loadRelaxed()); }

private:
    bool ensureConnected(QString* errorOut);
    bool authenticate(const SessionProfile& profile, QString* errorOut);
    void cleanup();
    QString resolvePath(const QString& path) const;
    bool uploadPathRec(const QString& localPath, const QString& remoteDir, void* sftp);
    bool mkdirP(const QString& remoteDir, void* sftp);
    bool ensureParentDirExists(const QString& remoteFilePath, void* sftp);
    void vlog(const QString& msg);
    QString sftpErrorString() const;

    void* m_session = nullptr; // ssh_session
    void* m_sftp = nullptr;    // sftp_session
    SshProxyTunnel m_proxyTunnel;
    QString m_cwd;
    bool m_connected = false;
    bool m_verbose = false;
    QAtomicInteger<bool> m_cancelRequested = false;
    QAtomicInteger<bool> m_closing = false;
};
