#include "core/CliLaunch.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>

#include <cassert>

namespace {
CliLaunch::Request parse(const QStringList& args)
{
    QCommandLineParser parser;
    CliLaunch::configureParser(parser);
    CliLaunch::addStandardOptions(parser);
    const bool ok = parser.parse(
        QStringList{QStringLiteral("clientosh"), QStringLiteral("ssh")} + args);
    assert(ok);
    return CliLaunch::parse(parser);
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    CliLaunch::Request r = parse({QStringLiteral("root@example.com:2222")});
    assert(r.error.isEmpty() && r.launch);
    assert(r.profile.user == QStringLiteral("root"));
    assert(r.profile.host == QStringLiteral("example.com"));
    assert(r.profile.port == 2222);

    // A bare IPv6 address must not lose its last group to the port.
    r = parse({QStringLiteral("root@fe80::1:22")});
    assert(r.error.isEmpty());
    assert(r.profile.host == QStringLiteral("fe80::1:22"));
    assert(r.profile.port == 22);

    r = parse({QStringLiteral("root@[::1]:2200")});
    assert(r.error.isEmpty());
    assert(r.profile.host == QStringLiteral("::1"));
    assert(r.profile.port == 2200);

    assert(!parse({QStringLiteral("root@example.com:ssh")}).error.isEmpty());
    assert(!parse({QStringLiteral("root@example.com:70000")}).error.isEmpty());

    r = parse({QStringLiteral("--identity"), QStringLiteral("~/.ssh/id_test"),
               QStringLiteral("root@example.com")});
    assert(r.error.isEmpty());
    assert(r.profile.privateKeyPath == QDir::homePath() + QStringLiteral("/.ssh/id_test"));
    return 0;
}
