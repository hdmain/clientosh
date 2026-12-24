#include "HostKeyStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>

#include <cassert>

using namespace HostKeyStore;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("clientosh-hostkey-test"));
    app.setApplicationName(QStringLiteral("clientosh-hostkey-test"));
    QStandardPaths::setTestModeEnabled(true);
    QFile::remove(filePath());

    const Key a{"ssh-ed25519", QByteArray("key-a").toBase64()};
    const Key b{"ssh-rsa", QByteArray("key-b").toBase64()};
    const QString host = QStringLiteral("Example.org");
    Key stored;

    // sha256("abc"), as ssh-keygen would print it
    assert(Key({"x", QByteArray("abc").toBase64()}).fingerprint()
           == QStringLiteral("SHA256:ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0"));

    assert(check(host, 22, a) == Status::Unknown);
    assert(trust(host, 22, a));
    assert(check(QStringLiteral("example.ORG "), 22, a) == Status::Trusted);
    assert(check(host, 2222, a) == Status::Unknown);
    assert(check(QStringLiteral("ample.org"), 22, a) == Status::Unknown);
    assert(check(host, 22, b, &stored) == Status::Changed && stored.base64 == a.base64);

    assert(trust(QStringLiteral("::1"), 22, a));
    assert(trust(host, 22, b)); // replaces a, keeps the other host
    assert(check(host, 22, b) == Status::Trusted);
    assert(check(host, 22, a) == Status::Changed);
    assert(check(QStringLiteral("::1"), 22, a) == Status::Trusted);

    // One host must not be able to add a line for another.
    assert(!trust(QStringLiteral("x\n[victim]:22"), 22, a));
    assert(check(QStringLiteral("a b"), 22, a) == Status::Error);

    // Damage must not turn a known host into a new one.
    QFile file(filePath());
    assert(file.open(QIODevice::WriteOnly));
    file.write("[example.org]:22 ssh-rsa\r\n[ok]:22 ssh-ed25519 " + a.base64 + "\r\n");
    file.close();
    assert(check(host, 22, a) == Status::Error);
    assert(check(QStringLiteral("ok"), 22, a) == Status::Trusted);

    // Unreadable or unwritable store: accepted for this run only.
    file.remove();
    QDir().mkpath(filePath());
    assert(check(host, 22, a) == Status::Error);
    assert(!trust(host, 22, a));
    assert(check(host, 22, a) == Status::Trusted);
    assert(check(host, 22, b) == Status::Changed);
    QDir().rmdir(filePath());
    return 0;
}
