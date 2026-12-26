#include "LocalFileClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace {

QString shown(const QString& path)
{
    return QDir::toNativeSeparators(path);
}

bool isLinkOrJunction(const QFileInfo& info)
{
    return info.isSymbolicLink() || info.isJunction();
}

/** Folder path with links resolved, for comparing locations. */
QString realPath(const QString& path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(path) : canonical;
}

Qt::CaseSensitivity pathCase()
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    return Qt::CaseInsensitive;
#else
    return Qt::CaseSensitive;
#endif
}

} // namespace

bool LocalFileClient::isDriveList(const QString& path)
{
#ifdef Q_OS_WIN
    return path == QLatin1String("/");
#else
    Q_UNUSED(path)
    return false;
#endif
}

QString LocalFileClient::resolve(const QString& path)
{
    QString p = QDir::fromNativeSeparators(path.trimmed().isEmpty() ? QDir::homePath() : path);
    if (p == QLatin1String("~") || p.startsWith(QLatin1String("~/"))) {
        p = QDir::homePath() + p.mid(1);
    }
#ifdef Q_OS_WIN
    if (isDriveList(p)) {
        return p;
    }
    const auto drive = [](const QString& s, int at) {
        return s.size() > at + 1 && s.at(at).isLetter() && s.at(at + 1) == QLatin1Char(':');
    };
    if (p.startsWith(QLatin1Char('/')) && drive(p, 1)) {
        p.remove(0, 1);
    }
    if (p.size() == 2 && drive(p, 0)) {
        p += QLatin1Char('/'); // "C:" alone means the current folder of that drive
    }
#endif
    return QDir::cleanPath(QDir::isAbsolutePath(p) ? p : QDir::home().absoluteFilePath(p));
}

QString LocalFileClient::parentPath(const QString& path)
{
    if (isDriveList(path)) {
        return path;
    }
    QDir dir(path);
    if (dir.isRoot()) {
        return QStringLiteral("/");
    }
    const QString parent = QFileInfo(QDir::cleanPath(path)).path();
#ifdef Q_OS_WIN
    // "//server/share" has nothing above it that can be listed.
    if (path.startsWith(QLatin1String("//"))
        && QDir::cleanPath(path).count(QLatin1Char('/')) <= 3) {
        return QStringLiteral("/");
    }
#endif
    return parent;
}

void LocalFileClient::connectHost(const SessionProfile& profile)
{
    const QString start = resolve(profile.host);
    emit connected(isDriveList(start) || QFileInfo(start).isDir() ? start : resolve(QString()));
}

void LocalFileClient::disconnectHost()
{
    emit disconnected();
}

void LocalFileClient::listDirectory(const QString& path)
{
    const QString target = resolve(path);
    QVector<SftpEntry> entries;
    if (isDriveList(target)) {
        const QFileInfoList drives = QDir::drives();
        for (const QFileInfo& drive : drives) {
            SftpEntry e;
            e.name = drive.absolutePath().left(2);
            e.isDir = true;
            e.longName = QStringLiteral("drive");
            entries.push_back(e);
        }
        emit directoryListed(target, entries);
        return;
    }

    const QDir dir(target);
    if (!dir.exists() || !dir.isReadable()) {
        emit errorOccurred(QStringLiteral("cannot open folder %1").arg(shown(target)));
        return;
    }
    const QFileInfoList list = dir.entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase | QDir::LocaleAware);
    entries.reserve(list.size());
    for (const QFileInfo& info : list) {
        SftpEntry e;
        e.name = info.fileName();
        e.isLink = isLinkOrJunction(info);
        // A Windows shortcut is a file, although Qt looks through it.
        const bool folder = info.isDir() && !info.isShortcut();
        e.isDir = folder && !e.isLink;
        e.linkToDir = folder && e.isLink;
        e.hidden = info.isHidden();
        e.size = folder ? 0 : quint64(qMax<qint64>(0, info.size()));
        e.longName = e.isDir ? QStringLiteral("dir")
                             : e.isLink ? QStringLiteral("link") : QStringLiteral("file");
        entries.push_back(e);
    }
    emit directoryListed(target, entries);
}

bool LocalFileClient::copyFile(const QString& from, const QString& to, QString* error)
{
    const auto fail = [&](const QString& path, const QString& why) {
        *error = QStringLiteral("%1: %2").arg(shown(path), why);
        return false;
    };
    QFile in(from);
    if (!in.open(QIODevice::ReadOnly)) {
        return fail(from, in.errorString());
    }
    // The existing file stays untouched unless the whole copy succeeds.
    QSaveFile out(to);
    if (!out.open(QIODevice::WriteOnly)) {
        return fail(to, out.errorString());
    }
    const QString label = QFileInfo(from).fileName();
    const qint64 total = in.size();
    qint64 done = 0;
    QByteArray buf(1024 * 1024, Qt::Uninitialized);
    for (;;) {
        if (isCancelled()) {
            *error = QStringLiteral("cancelled");
            return false;
        }
        const qint64 n = in.read(buf.data(), buf.size());
        if (n < 0) {
            return fail(from, in.errorString());
        }
        if (n == 0) {
            break;
        }
        if (out.write(buf.constData(), n) != n) {
            return fail(to, out.errorString());
        }
        done += n;
        emit transferProgress(label, done, total);
    }
    out.flush();
    out.setFileTime(in.fileTime(QFileDevice::FileModificationTime),
                    QFileDevice::FileModificationTime);
#ifndef Q_OS_WIN
    out.setPermissions(in.permissions()); // keeps scripts executable
#endif
    return out.commit() || fail(to, out.errorString());
}

bool LocalFileClient::copyTree(const QString& from, const QString& to, int* skipped, QString* error)
{
    if (!QDir().mkpath(to)) {
        *error = QStringLiteral("cannot create folder %1").arg(shown(to));
        return false;
    }
    const QDir source(from);
    if (!source.isReadable()) {
        *error = QStringLiteral("cannot open folder %1").arg(shown(from));
        return false;
    }
    const QFileInfoList list = source.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System
                                                    | QDir::NoDotAndDotDot);
    for (const QFileInfo& info : list) {
        if (isCancelled()) {
            *error = QStringLiteral("cancelled");
            return false;
        }
        const QString path = source.filePath(info.fileName());
        const QString target = to + QLatin1Char('/') + info.fileName();
        const bool folder = info.isDir() && !info.isShortcut();
        if (folder && !isLinkOrJunction(info)) {
            if (!copyTree(path, target, skipped, error)) {
                return false;
            }
        } else if (!folder && (info.isFile() || info.isShortcut())) {
            if (!copyFile(path, target, error)) {
                return false;
            }
        } else {
            ++*skipped; // folder links can loop; devices and broken links cannot be read
        }
    }
    return true;
}

void LocalFileClient::copyAndReport(const QString& from, const QString& to)
{
    beginTransfer();
    const QFileInfo source(from);
    const QFileInfo target(to);
    const QString name = source.fileName();
    const bool folder = source.isDir() && !source.isShortcut();
    if (!source.exists() && !source.isShortcut()) {
        emit transferFinished(false, QStringLiteral("%1 does not exist").arg(shown(from)));
        return;
    }
    const QString realFrom = realPath(from);
    const QString realTo = realPath(target.path()) + QLatin1Char('/') + target.fileName();
    if (realFrom.compare(realTo, pathCase()) == 0) {
        emit transferFinished(false, QStringLiteral("%1 is already in this folder").arg(name));
        return;
    }
    if (folder && realTo.startsWith(realFrom + QLatin1Char('/'), pathCase())) {
        emit transferFinished(false, QStringLiteral("cannot copy folder %1 into itself").arg(name));
        return;
    }
    if (target.exists() && target.isDir() != folder) {
        emit transferFinished(false, QStringLiteral("%1 already exists and is not a %2")
                                         .arg(shown(to), folder ? QStringLiteral("folder")
                                                                : QStringLiteral("file")));
        return;
    }

    QString error;
    int skipped = 0;
    const bool ok = folder ? copyTree(from, to, &skipped, &error) : copyFile(from, to, &error);
    if (!ok) {
        emit transferFinished(false, isCancelled() ? QStringLiteral("cancelled")
                                                   : QStringLiteral("copy failed: %1").arg(error));
        return;
    }
    QString message = QStringLiteral("copied %1").arg(name);
    if (skipped > 0) {
        message += QStringLiteral(" (%1 links or special files skipped)").arg(skipped);
    }
    emit transferFinished(true, message);
}

void LocalFileClient::downloadFile(const QString& remotePath, const QString& localPath)
{
    copyAndReport(resolve(remotePath), resolve(localPath));
}

void LocalFileClient::uploadFile(const QString& localPath, const QString& remotePath)
{
    copyAndReport(resolve(localPath), resolve(remotePath));
}

void LocalFileClient::uploadPath(const QString& localPath, const QString& remotePath)
{
    const QString from = resolve(localPath);
    const QString dir = resolve(remotePath);
    const QString name = QFileInfo(from).fileName();
    if (isDriveList(dir) || name.isEmpty()) { // a whole drive has no name
        emit transferFinished(false, QStringLiteral("open a drive or folder first"));
        return;
    }
    copyAndReport(from, QDir(dir).filePath(name));
}

void LocalFileClient::makeDirectory(const QString& path)
{
    const QString target = resolve(path);
    if (QFileInfo::exists(target)) {
        emit operationFinished(false, QStringLiteral("%1 already exists").arg(shown(target)));
        return;
    }
    const bool ok = QDir().mkdir(target);
    emit operationFinished(ok, ok ? QStringLiteral("folder created")
                                  : QStringLiteral("cannot create folder %1").arg(shown(target)));
}

void LocalFileClient::removePath(const QString& path, bool isDir)
{
    Q_UNUSED(isDir)
    const QString target = resolve(path);
    if (isDriveList(target) || QDir(target).isRoot()) {
        emit operationFinished(false, QStringLiteral("a drive cannot be deleted"));
        return;
    }
    QFile file(target);
    const bool ok = file.moveToTrash();
    emit operationFinished(ok, ok ? QStringLiteral("moved to trash")
                                  : QStringLiteral("cannot move %1 to the trash: %2")
                                        .arg(shown(target), file.errorString()));
}

void LocalFileClient::renamePath(const QString& from, const QString& to)
{
    const QString source = resolve(from);
    const QString target = resolve(to);
    if (isDriveList(source) || QDir(source).isRoot()) {
        emit operationFinished(false, QStringLiteral("a drive cannot be renamed"));
        return;
    }
    // Changing only the case of a name finds the same file under the new one.
    if (QFileInfo::exists(target) && source.compare(target, pathCase()) != 0) {
        emit operationFinished(false, QStringLiteral("%1 already exists").arg(shown(target)));
        return;
    }
    const bool ok = QDir().rename(source, target);
    emit operationFinished(ok, ok ? QStringLiteral("renamed")
                                  : QStringLiteral("cannot rename %1").arg(shown(source)));
}
