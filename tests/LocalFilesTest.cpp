#include "LocalFileClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cassert>

// Works only inside its own temporary folder and never calls removePath().

namespace {
void put(const QString& path, const QByteArray& data)
{
    QFile f(path);
    const bool open = f.open(QIODevice::WriteOnly);
    assert(open);
    f.write(data);
}

QByteArray get(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    assert(tmp.isValid());
    const QString root = QDir(tmp.path()).canonicalPath();
    QDir(root).mkpath(QStringLiteral("src/deep"));
    QDir(root).mkpath(QStringLiteral("dst"));
    put(root + "/src/a.txt", "alpha");
    put(root + "/src/deep/b.txt", "beta");
    put(root + "/src/.dot", "dot");

    LocalFileClient client;
    bool ok = false;
    QString message;
    QVector<SftpEntry> entries;
    QString listed;
    int errors = 0;
    const auto result = [&](bool o, const QString& m) { ok = o; message = m; };
    QObject::connect(&client, &SftpClient::transferFinished, result);
    QObject::connect(&client, &SftpClient::operationFinished, result);
    QObject::connect(&client, &SftpClient::errorOccurred, [&]() { ++errors; });
    QObject::connect(&client, &SftpClient::directoryListed,
                     [&](const QString& path, const QVector<SftpEntry>& e) { listed = path; entries = e; });

    client.listDirectory(root + "/src");
    assert(listed == root + "/src" && entries.size() == 3);
    assert(entries.first().name == QLatin1String("deep") && entries.first().isDir);
    client.listDirectory(root + "/nope");
    assert(errors == 1);

    // Whole folder, then again over the existing copy.
    client.uploadPath(root + "/src", root + "/dst");
    assert(ok && get(root + "/dst/src/deep/b.txt") == "beta" && get(root + "/dst/src/.dot") == "dot");
    put(root + "/src/a.txt", "changed");
    client.uploadPath(root + "/src", root + "/dst");
    assert(ok && get(root + "/dst/src/a.txt") == "changed");

    // Copies that would destroy or endlessly repeat their source.
    client.uploadPath(root + "/src/a.txt", root + "/src");
    assert(!ok && get(root + "/src/a.txt") == "changed");
    client.uploadPath(root + "/src", root + "/src/deep");
    assert(!ok && !QFile::exists(root + "/src/deep/src"));
    QDir(root).mkpath(QStringLiteral("dst/a.txt"));
    client.uploadPath(root + "/src/a.txt", root + "/dst");
    assert(!ok && QFileInfo(root + "/dst/a.txt").isDir());

    // The owner is closing: nothing may be started any more.
    {
        LocalFileClient closing;
        bool refused = false;
        QObject::connect(&closing, &SftpClient::transferFinished,
                         [&](bool o, const QString&) { refused = !o; });
        closing.requestClose();
        closing.uploadPath(root + "/src/deep/b.txt", root + "/dst/src");
        assert(refused && !QFile::exists(root + "/dst/src/b.txt"));
    }

    client.makeDirectory(root + "/new");
    assert(ok && QFileInfo(root + "/new").isDir());
    client.makeDirectory(root + "/new");
    assert(!ok);
    client.renamePath(root + "/new", root + "/NEW"); // only the case changes
    assert(ok && QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot).contains(QLatin1String("NEW")));
    client.renamePath(root + "/src/a.txt", root + "/src/.dot"); // never overwrites
    assert(!ok && get(root + "/src/.dot") == "dot");

    assert(LocalFileClient::parentPath(root + "/src") == root);
#ifdef Q_OS_WIN
    assert(LocalFileClient::resolve("C:") == QLatin1String("C:/"));
    assert(LocalFileClient::resolve("/C:/Users") == QLatin1String("C:/Users"));
    assert(LocalFileClient::resolve("C:\\Users\\") == QLatin1String("C:/Users"));
    assert(LocalFileClient::parentPath("C:/Users") == QLatin1String("C:/"));
    assert(LocalFileClient::parentPath("C:/") == QLatin1String("/"));
    assert(LocalFileClient::parentPath("//server/share") == QLatin1String("/"));
    assert(LocalFileClient::parentPath("//server/share/x") == QLatin1String("//server/share"));
    client.listDirectory("/");
    assert(listed == QLatin1String("/") && !entries.isEmpty() && entries.first().name.size() == 2);
#else
    assert(LocalFileClient::parentPath("/usr") == QLatin1String("/"));
    // Folder links are not followed: this one points back at its parent.
    QFile::link(root + "/src", root + "/src/loop");
    client.uploadPath(root + "/src", root + "/NEW");
    assert(ok && !QFile::exists(root + "/NEW/src/loop") && message.contains(QLatin1String("skipped")));
#endif
    return 0;
}
