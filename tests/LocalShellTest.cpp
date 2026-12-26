#include "LocalShellSession.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <cassert>
#include <functional>

namespace {
bool waitFor(const std::function<bool()>& done, int ms = 20000)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < ms) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return done();
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    // The plainest shell of each system: no profile that could be slow or noisy.
    QString shell;
#ifdef Q_OS_WIN
    const QString suffix = QStringLiteral("cmd.exe");
    const QByteArray sum = "set /a 1200+34\r";
    const QByteArray size = "mode con\r";
#else
    const QString suffix = QStringLiteral("/sh");
    const QByteArray sum = "echo $((1200+34))\r";
    const QByteArray size = "stty size\r";
#endif
    const auto shells = LocalShellSession::availableShells();
    assert(!shells.isEmpty());
    for (const LocalShell& s : shells) {
        assert(!s.name.isEmpty());
        if (s.program.endsWith(suffix, Qt::CaseInsensitive)) {
            shell = s.program;
        }
    }
    assert(!shell.isEmpty());

    int up = 0;
    int down = 0;
    int errors = 0;
    QByteArray out;
    LocalShellSession session;
    QObject::connect(&session, &LocalShellSession::connected, &app, [&]() { ++up; });
    QObject::connect(&session, &LocalShellSession::disconnected, &app, [&]() { ++down; });
    QObject::connect(&session, &LocalShellSession::errorOccurred, &app, [&]() { ++errors; });
    QObject::connect(&session, &LocalShellSession::dataReceived, &app,
                     [&](const QByteArray& data) { out += data; });

    // Input reaches the shell and its output comes back.
    session.resizePty(90, 30);
    session.connectTo(shell);
    bool ok = waitFor([&]() { return up == 1; });
    assert(ok);
    session.sendData(sum);
    ok = waitFor([&]() { return out.contains("1234"); });
    assert(ok);

    // A resize is visible to programs in the terminal.
    session.resizePty(117, 33);
    QThread::msleep(300);
    out.clear();
    session.sendData(size);
    ok = waitFor([&]() { return out.contains("117"); });
    assert(ok);

    // Reconnecting a running session replaces the shell.
    session.connectTo(shell);
    ok = waitFor([&]() { return up == 2 && down == 1; });
    assert(ok);

    // The shell ending by itself is reported, and it can be started again.
    session.sendData("exit\r");
    ok = waitFor([&]() { return down == 2; });
    assert(ok);
    session.connectTo(shell);
    ok = waitFor([&]() { return up == 3; });
    assert(ok);
    session.disconnectFromHost();
    ok = waitFor([&]() { return down == 3; });
    assert(ok);
    assert(errors == 0);

    session.connectTo(QStringLiteral("/no/such/shell"));
    ok = waitFor([&]() { return errors == 1; });
    assert(ok);
    assert(up == 3);
    return 0;
}
