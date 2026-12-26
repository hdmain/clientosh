#pragma once

#include "SftpClient.h"

#include <functional>

/**
 * The file manager's backend for folders on this computer. Same interface as the
 * SFTP one, with "remote" paths being local ones that use '/' as the separator.
 * On Windows "/" lists the drives.
 */
class LocalFileClient : public SftpClient
{
    Q_OBJECT

public:
    using SftpClient::SftpClient;

    static QString parentPath(const QString& path);
    /** Absolute, clean form of a path; accepts "/C:/x" and "C:" on Windows. */
    static QString resolve(const QString& path);
    /** True for the list of drives, which is not a real folder. */
    static bool isDriveList(const QString& path);

public slots:
    void connectHost(const SessionProfile& profile) override;
    void disconnectHost() override;
    void listDirectory(const QString& path) override;
    void downloadFile(const QString& remotePath, const QString& localPath) override;
    void uploadFile(const QString& localPath, const QString& remotePath) override;
    /** Copies a file or a folder into the folder @p remotePath. */
    void uploadPath(const QString& localPath, const QString& remotePath) override;
    void makeDirectory(const QString& path) override;
    /** Moves to the recycle bin; never deletes permanently. */
    void removePath(const QString& path, bool isDir) override;
    void renamePath(const QString& from, const QString& to) override;

private:
    bool copyFile(const QString& from, const QString& to, QString* error);
    bool copyTree(const QString& from, const QString& to, int* skipped, QString* error);
    void copyAndReport(const QString& from, const QString& to);
};
