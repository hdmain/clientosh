#include "LocalShellSession.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>

#include <string>
#include <thread>
#include <vector>
#else
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

extern char** environ;
#endif

LocalShellSession::LocalShellSession(QObject* parent)
    : QThread(parent)
{
#ifdef Q_OS_WIN
    m_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
#else
    if (pipe(m_wakePipe) == 0) {
        for (const int fd : m_wakePipe) {
            fcntl(fd, F_SETFD, FD_CLOEXEC);
            fcntl(fd, F_SETFL, O_NONBLOCK);
        }
    }
#endif
}

LocalShellSession::~LocalShellSession()
{
    disconnectFromHost();
    if (!wait(8000)) {
        terminate();
        wait(2000);
    }
#ifdef Q_OS_WIN
    if (m_wakeEvent) {
        CloseHandle(m_wakeEvent);
    }
#else
    for (const int fd : m_wakePipe) {
        if (fd >= 0) {
            close(fd);
        }
    }
#endif
}

void LocalShellSession::wake()
{
#ifdef Q_OS_WIN
    SetEvent(m_wakeEvent);
#else
    const char byte = 0;
    // A full pipe already guarantees a wake-up.
    [[maybe_unused]] const ssize_t n = write(m_wakePipe[1], &byte, 1);
#endif
}

void LocalShellSession::connectTo(const QString& program)
{
    {
        QMutexLocker lock(&m_mutex);
        m_program = program;
        m_pendingWrite.clear();
        // Not isRunning(): the thread may be past its last restart check already.
        if (m_active) {
            m_restartRequested = true;
            m_stopRequested = true;
            wake();
            return;
        }
        m_stopRequested = false;
        m_restartRequested = false;
        m_active = true;
    }
    wait(); // a previous run may still be returning; start() would be ignored
    start();
}

void LocalShellSession::disconnectFromHost()
{
    QMutexLocker lock(&m_mutex);
    m_stopRequested = true;
    m_restartRequested = false;
    wake();
}

void LocalShellSession::sendData(const QByteArray& data)
{
    QMutexLocker lock(&m_mutex);
    m_pendingWrite.append(data);
    wake();
}

void LocalShellSession::resizePty(int cols, int rows)
{
    QMutexLocker lock(&m_mutex);
    cols = qBound(1, cols, 32767);
    rows = qBound(1, rows, 32767);
    if (cols == m_cols && rows == m_rows) {
        return; // every resize makes the shell repaint
    }
    m_cols = cols;
    m_rows = rows;
    m_resizePending = true;
    wake();
}

LocalShellSession::Pending LocalShellSession::takePending()
{
    QMutexLocker lock(&m_mutex);
    Pending p;
    p.data.swap(m_pendingWrite);
    p.cols = m_cols;
    p.rows = m_rows;
    p.resize = m_resizePending;
    p.stop = m_stopRequested;
    m_resizePending = false;
    return p;
}

void LocalShellSession::run()
{
    for (;;) {
        runAttempt();
        {
            QMutexLocker lock(&m_mutex);
            if (!m_restartRequested) {
                // Same lock as connectTo(): from here on it starts a new thread run.
                m_active = false;
                return;
            }
            m_restartRequested = false;
            m_stopRequested = false;
        }
        emit statusChanged(QStringLiteral("restarting shell…"));
    }
}

#ifdef Q_OS_WIN

namespace {

// Resolved at run time: ConPTY needs Windows 10 1809, the rest of the app does not.
struct ConPtyApi {
    using Create = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, void**);
    using Resize = HRESULT(WINAPI*)(void*, COORD);
    using Close = void(WINAPI*)(void*);
    Create create = nullptr;
    Resize resize = nullptr;
    Close close = nullptr;

    ConPtyApi()
    {
        const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        const auto load = [kernel](auto& fn, const char* name) {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(
                reinterpret_cast<void*>(GetProcAddress(kernel, name)));
        };
        load(create, "CreatePseudoConsole");
        load(resize, "ResizePseudoConsole");
        load(close, "ClosePseudoConsole");
    }
    bool available() const { return create && resize && close; }
};

constexpr DWORD_PTR kAttributePseudoConsole = 0x00020016; // PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE

QString windowsError(DWORD code)
{
    return qt_error_string(int(code)).trimmed();
}

QString shellArguments(const QString& program)
{
    const QString exe = QFileInfo(program).fileName().toLower();
    if (exe == QLatin1String("bash.exe")) {
        return QStringLiteral(" --login -i"); // Git Bash needs its profile for PATH
    }
    if (exe == QLatin1String("wsl.exe")) {
        return QStringLiteral(" ~"); // Linux home instead of /mnt/c/...
    }
    return {};
}

} // namespace

QVector<LocalShell> LocalShellSession::availableShells()
{
    QVector<LocalShell> out;
    const auto add = [&out](const QString& name, const QString& path) {
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            out.push_back({name, QDir::cleanPath(path)});
        }
    };
    const QString system = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"))
        + QStringLiteral("/System32/");
    add(QStringLiteral("PowerShell 7"), QStandardPaths::findExecutable(QStringLiteral("pwsh")));
    add(QStringLiteral("PowerShell"), system + QStringLiteral("WindowsPowerShell/v1.0/powershell.exe"));
    add(QStringLiteral("Command Prompt"), system + QStringLiteral("cmd.exe"));
    for (const auto root : {"HKEY_LOCAL_MACHINE", "HKEY_CURRENT_USER"}) {
        const QSettings git(QLatin1String(root) + QStringLiteral("\\SOFTWARE\\GitForWindows"),
                            QSettings::NativeFormat);
        const QString path = git.value(QStringLiteral("InstallPath")).toString();
        if (!path.isEmpty() && QFileInfo::exists(path + QStringLiteral("/bin/bash.exe"))) {
            add(QStringLiteral("Git Bash"), path + QStringLiteral("/bin/bash.exe"));
            break;
        }
    }
    // wsl.exe is part of Windows even when no distribution is installed.
    const QSettings wsl(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\"
                                       "CurrentVersion\\Lxss"),
                        QSettings::NativeFormat);
    if (!wsl.value(QStringLiteral("DefaultDistribution")).toString().isEmpty()) {
        add(QStringLiteral("WSL"), system + QStringLiteral("wsl.exe"));
    }
    return out;
}

void LocalShellSession::runAttempt()
{
    static const ConPtyApi api;
    if (!api.available()) {
        emit errorOccurred(QStringLiteral("the local terminal needs Windows 10 version 1809 or newer"));
        return;
    }
    QString program;
    COORD size;
    {
        QMutexLocker lock(&m_mutex);
        program = m_program;
        size = {SHORT(m_cols), SHORT(m_rows)};
        m_resizePending = false;
    }

    HANDLE ptyIn = nullptr;
    HANDLE inWrite = nullptr;
    HANDLE outRead = nullptr;
    HANDLE ptyOut = nullptr;
    void* pty = nullptr;
    const auto closeHandle = [](HANDLE& h) {
        if (h) {
            CloseHandle(h);
            h = nullptr;
        }
    };
    HRESULT created = E_FAIL;
    if (CreatePipe(&ptyIn, &inWrite, nullptr, 0) && CreatePipe(&outRead, &ptyOut, nullptr, 0)) {
        created = api.create(size, ptyIn, ptyOut, 0, &pty);
    }
    if (FAILED(created)) {
        const QString error = windowsError(DWORD(created));
        for (HANDLE* h : {&ptyIn, &inWrite, &outRead, &ptyOut}) {
            closeHandle(*h);
        }
        emit errorOccurred(QStringLiteral("cannot create a local terminal: %1").arg(error));
        return;
    }
    // The pseudo console keeps its own copies.
    closeHandle(ptyIn);
    closeHandle(ptyOut);

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<char> attrs(attrSize);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    // Without this the shell would inherit redirected handles of this process
    // and talk to them instead of the pseudo console.
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());

    const std::wstring application = QDir::toNativeSeparators(program).toStdWString();
    std::wstring command = L"\"" + application + L"\"" + shellArguments(program).toStdWString();
    const std::wstring home = QDir::toNativeSeparators(QDir::homePath()).toStdWString();
    PROCESS_INFORMATION process{};
    DWORD error = 0;
    if (InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attrSize)) {
        if (!UpdateProcThreadAttribute(si.lpAttributeList, 0, kAttributePseudoConsole, pty,
                                       sizeof(pty), nullptr, nullptr)
            || !CreateProcessW(application.c_str(), command.data(), nullptr, nullptr, FALSE,
                               EXTENDED_STARTUPINFO_PRESENT, nullptr, home.c_str(),
                               &si.StartupInfo, &process)) {
            error = GetLastError();
        }
        DeleteProcThreadAttributeList(si.lpAttributeList);
    } else {
        error = GetLastError();
    }

    if (!process.hProcess) {
        closeHandle(outRead); // nobody reads it: closing the console must not wait for us
        api.close(pty);
        closeHandle(inWrite);
        emit errorOccurred(QStringLiteral("cannot start %1: %2")
                               .arg(QDir::toNativeSeparators(program), windowsError(error)));
        return;
    }
    CloseHandle(process.hThread);
    emit connected();

    // Reading blocks and has to go on while the pseudo console is being closed,
    // because closing it waits until its last output has been taken.
    std::thread reader([this, outRead]() {
        char buf[16384];
        DWORD n = 0;
        while (ReadFile(outRead, buf, sizeof(buf), &n, nullptr) && n > 0) {
            emit dataReceived(QByteArray(buf, int(n)));
        }
    });

    for (;;) {
        const HANDLE handles[] = {m_wakeEvent, process.hProcess};
        if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) != WAIT_OBJECT_0) {
            break; // the shell has exited
        }
        const Pending p = takePending();
        if (p.stop) {
            break;
        }
        if (p.resize) {
            api.resize(pty, {SHORT(p.cols), SHORT(p.rows)});
        }
        DWORD off = 0;
        while (off < DWORD(p.data.size())) {
            DWORD written = 0;
            if (!WriteFile(inWrite, p.data.constData() + off, DWORD(p.data.size()) - off,
                           &written, nullptr)) {
                break;
            }
            off += written;
        }
    }

    // Closing ends whatever still runs inside. It may block, and a shell that was only
    // just started is not attached yet and would never notice, hence the time limit.
    std::thread closer([pty]() { api.close(pty); });
    if (WaitForSingleObject(process.hProcess, 2000) == WAIT_TIMEOUT) {
        TerminateProcess(process.hProcess, 1);
    }
    closer.join();
    reader.join();
    closeHandle(inWrite);
    closeHandle(outRead);
    CloseHandle(process.hProcess);
    emit disconnected();
}

#else // POSIX

QVector<LocalShell> LocalShellSession::availableShells()
{
    QVector<LocalShell> out;
    const auto add = [&out](const QString& path) {
        const QFileInfo info(path);
        if (!info.isFile() || !info.isExecutable()) {
            return;
        }
        const QString name = info.fileName();
        for (const LocalShell& known : std::as_const(out)) {
            if (known.name == name) {
                return; // /bin/bash and /usr/bin/bash
            }
        }
        out.push_back({name, path});
    };
    add(qEnvironmentVariable("SHELL"));
    if (const passwd* pw = getpwuid(getuid()); pw && pw->pw_shell) {
        add(QFile::decodeName(pw->pw_shell));
    }
    QFile list(QStringLiteral("/etc/shells"));
    if (list.open(QIODevice::ReadOnly | QIODevice::Text)) {
        while (!list.atEnd()) {
            const QByteArray line = list.readLine().trimmed();
            if (line.startsWith('/')) {
                add(QFile::decodeName(line));
            }
        }
    }
    add(QStringLiteral("/bin/sh"));
    return out;
}

void LocalShellSession::runAttempt()
{
    QString program;
    winsize size{};
    {
        QMutexLocker lock(&m_mutex);
        program = m_program;
        size.ws_col = static_cast<unsigned short>(m_cols);
        size.ws_row = static_cast<unsigned short>(m_rows);
        m_resizePending = false;
    }

    const auto fail = [this](const QString& what, int code) {
        emit errorOccurred(QStringLiteral("%1: %2").arg(what, QString::fromLocal8Bit(strerror(code))));
    };
    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    const char* slaveName = nullptr;
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0
        || !(slaveName = ptsname(master))) {
        const int code = errno;
        if (master >= 0) {
            close(master);
        }
        fail(QStringLiteral("cannot create a local terminal"), code);
        return;
    }
    fcntl(master, F_SETFD, FD_CLOEXEC);

    // Everything the child needs is prepared here: between fork() and exec() only
    // async-signal-safe calls are allowed in a threaded program.
    const QByteArray slave(slaveName);
    const QByteArray path = QFile::encodeName(program);
    const QByteArray home = QFile::encodeName(QDir::homePath());
    QByteArray argv0 = QFile::encodeName(QFileInfo(program).fileName());
#ifdef Q_OS_MACOS
    // Apps started from Finder get a minimal PATH; a login shell builds the real one.
    argv0.prepend('-');
#endif
    char* argv[] = {argv0.data(), nullptr};

    std::vector<QByteArray> envStore;
    bool hasLocale = false;
    for (char** e = environ; e && *e; ++e) {
        const QByteArray var(*e);
        if (var.startsWith("TERM=") || var.startsWith("COLORTERM=") || var.startsWith("SHELL=")) {
            continue;
        }
        hasLocale = hasLocale || var.startsWith("LANG=") || var.startsWith("LC_ALL=")
            || var.startsWith("LC_CTYPE=");
        envStore.push_back(var);
    }
    envStore.push_back("TERM=xterm-256color");
    envStore.push_back("COLORTERM=truecolor");
    envStore.push_back("SHELL=" + path);
#ifdef Q_OS_MACOS
    if (!hasLocale) {
        envStore.push_back("LC_CTYPE=UTF-8");
    }
#else
    Q_UNUSED(hasLocale)
#endif
    std::vector<char*> env;
    for (QByteArray& var : envStore) {
        env.push_back(var.data());
    }
    env.push_back(nullptr);
    const long limit = sysconf(_SC_OPEN_MAX);
    const int maxFd = limit > 0 && limit < 65536 ? int(limit) : 65536;

    // Closed by a successful exec, otherwise carries its errno.
    int execPipe[2];
    if (pipe(execPipe) != 0) {
        const int code = errno;
        close(master);
        fail(QStringLiteral("cannot start a local shell"), code);
        return;
    }
    fcntl(execPipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(execPipe[1], F_SETFD, FD_CLOEXEC);

    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        const int tty = open(slave.constData(), O_RDWR); // becomes the controlling terminal
        if (tty >= 0) {
            ioctl(tty, TIOCSCTTY, 0);
            ioctl(tty, TIOCSWINSZ, &size);
            dup2(tty, 0);
            dup2(tty, 1);
            dup2(tty, 2);
            sigset_t none;
            sigemptyset(&none);
            sigprocmask(SIG_SETMASK, &none, nullptr);
            for (const int sig : {SIGPIPE, SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGCHLD, SIGTSTP}) {
                signal(sig, SIG_DFL);
            }
            for (int fd = 3; fd < maxFd; ++fd) {
                if (fd != execPipe[1]) {
                    close(fd); // sockets and files of this application
                }
            }
            if (chdir(home.constData()) != 0) {
                [[maybe_unused]] const int rc = chdir("/");
            }
            execve(path.constData(), argv, env.data());
        }
        const int code = errno;
        [[maybe_unused]] const ssize_t n = write(execPipe[1], &code, sizeof(code));
        _exit(127);
    }

    int childError = pid < 0 ? errno : 0;
    close(execPipe[1]);
    if (pid > 0) {
        ssize_t n;
        do {
            n = read(execPipe[0], &childError, sizeof(childError));
        } while (n < 0 && errno == EINTR);
    }
    close(execPipe[0]);
    if (childError != 0) {
        if (pid > 0) {
            waitpid(pid, nullptr, 0);
        }
        close(master);
        fail(QStringLiteral("cannot start %1").arg(program), childError);
        return;
    }

    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    emit connected();

    bool exited = false;
    QByteArray outgoing;
    char buf[16384];
    for (;;) {
        // The timeout notices a shell that ended while its background jobs keep the pty open.
        pollfd fds[2] = {{master, short(POLLIN | (outgoing.isEmpty() ? 0 : POLLOUT)), 0},
                         {m_wakePipe[0], POLLIN, 0}};
        const int ready = poll(fds, 2, 500);
        if (ready < 0 && errno != EINTR) {
            break;
        }
        if (ready > 0 && (fds[1].revents & POLLIN)) {
            while (read(m_wakePipe[0], buf, sizeof(buf)) > 0) {
            }
        }
        const Pending p = takePending();
        if (p.stop) {
            break;
        }
        if (p.resize) {
            size.ws_col = static_cast<unsigned short>(p.cols);
            size.ws_row = static_cast<unsigned short>(p.rows);
            ioctl(master, TIOCSWINSZ, &size);
        }
        outgoing += p.data;
        if (!outgoing.isEmpty()) {
            const ssize_t n = write(master, outgoing.constData(), size_t(outgoing.size()));
            if (n > 0) {
                outgoing.remove(0, int(n));
            }
        }
        if (ready > 0 && (fds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            const ssize_t n = read(master, buf, sizeof(buf));
            if (n > 0) {
                emit dataReceived(QByteArray(buf, int(n)));
                continue;
            }
            if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                break; // every program using the terminal has ended
            }
        }
        if (ready == 0 && waitpid(pid, nullptr, WNOHANG) == pid) {
            exited = true;
            break;
        }
    }

    if (!exited) {
        kill(-pid, SIGHUP);
    }
    close(master); // hangs up on whatever still uses the terminal
    for (int i = 0; !exited && i < 50; ++i) {
        exited = waitpid(pid, nullptr, WNOHANG) == pid;
        if (!exited) {
            msleep(20);
        }
    }
    if (!exited) {
        kill(-pid, SIGKILL);
        waitpid(pid, nullptr, 0);
    }
    emit disconnected();
}

#endif
