#include "HostKeyStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

QMutex g_mutex;
// Accepted by the user but not written to disk.
QHash<QByteArray, HostKeyStore::Key> g_unsaved;

/** Empty when the host name cannot be written as one field of a line. */
QByteArray entryName(const QString& host, int port)
{
    const QByteArray name = host.trimmed().toLower().toUtf8();
    if (name.isEmpty()) {
        return {};
    }
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u == 0x7f) {
            return {};
        }
    }
    return '[' + name + "]:" + QByteArray::number(port);
}

bool readLines(QList<QByteArray>* lines, QString* errorOut)
{
    QFile file(HostKeyStore::filePath());
    if (!file.exists()) {
        return true;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = QStringLiteral("cannot read %1: %2")
                            .arg(QDir::toNativeSeparators(file.fileName()), file.errorString());
        }
        return false;
    }
    const QByteArray content = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        if (errorOut) {
            *errorOut = QStringLiteral("cannot read %1: %2")
                            .arg(QDir::toNativeSeparators(file.fileName()), file.errorString());
        }
        return false;
    }
    for (const QByteArray& line : content.split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (!trimmed.isEmpty()) {
            lines->append(trimmed);
        }
    }
    return true;
}

bool isEntryFor(const QByteArray& line, const QByteArray& name)
{
    return line.startsWith(name + ' ');
}

} // namespace

QString HostKeyStore::Key::fingerprint() const
{
    const QByteArray hash = QCryptographicHash::hash(QByteArray::fromBase64(base64),
                                                     QCryptographicHash::Sha256);
    return QStringLiteral("SHA256:")
           + QString::fromLatin1(hash.toBase64(QByteArray::OmitTrailingEquals));
}

QString HostKeyStore::filePath()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    return dir + QLatin1String("/known_hosts");
}

HostKeyStore::Status HostKeyStore::check(const QString& host, int port, const Key& offered,
                                         Key* storedOut, QString* errorOut)
{
    const QByteArray name = entryName(host, port);
    if (name.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("invalid host name");
        }
        return Status::Error;
    }

    QMutexLocker lock(&g_mutex);
    Key stored = g_unsaved.value(name);
    if (stored.isEmpty()) {
        QList<QByteArray> lines;
        if (!readLines(&lines, errorOut)) {
            return Status::Error;
        }
        for (const QByteArray& line : std::as_const(lines)) {
            if (!isEntryFor(line, name)) {
                continue;
            }
            const QList<QByteArray> fields = line.simplified().split(' ');
            if (fields.size() < 3) {
                // Asking as if the host were new would hide a changed key.
                if (errorOut) {
                    *errorOut = QStringLiteral("damaged entry for this host in %1")
                                    .arg(QDir::toNativeSeparators(filePath()));
                }
                return Status::Error;
            }
            stored = Key{fields.at(1), fields.at(2)};
            break;
        }
    }

    if (storedOut) {
        *storedOut = stored;
    }
    if (stored.isEmpty()) {
        return Status::Unknown;
    }
    return !offered.isEmpty() && stored.base64 == offered.base64 ? Status::Trusted
                                                                 : Status::Changed;
}

bool HostKeyStore::trust(const QString& host, int port, const Key& key, QString* errorOut)
{
    const QByteArray name = entryName(host, port);
    if (name.isEmpty() || key.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("invalid host key");
        }
        return false;
    }

    QMutexLocker lock(&g_mutex);
    g_unsaved.insert(name, key);

    QList<QByteArray> lines;
    if (!readLines(&lines, errorOut)) {
        return false;
    }
    QByteArray content;
    for (const QByteArray& line : std::as_const(lines)) {
        if (!isEntryFor(line, name)) {
            content += line + '\n';
        }
    }
    content += name + ' ' + key.type + ' ' + key.base64 + '\n';

    QDir().mkpath(QFileInfo(filePath()).absolutePath());
    QSaveFile out(filePath());
    bool ok = out.open(QIODevice::WriteOnly);
    if (ok) {
#ifndef Q_OS_WIN
        out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
        ok = out.write(content) == content.size();
        ok = out.commit() && ok;
    }
    if (!ok) {
        if (errorOut) {
            *errorOut = QStringLiteral("cannot write %1: %2")
                            .arg(QDir::toNativeSeparators(filePath()), out.errorString());
        }
        return false;
    }
    g_unsaved.remove(name);
    return true;
}
