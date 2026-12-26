#pragma once

#include <QByteArray>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVector>

/** A command interpreter installed on this computer. */
struct LocalShell {
    QString name;    // shown to the user, e.g. "PowerShell"
    QString program; // absolute path
};

/**
 * Shell running on this computer behind a pseudo terminal: ConPTY on Windows,
 * a POSIX pty elsewhere. All blocking I/O stays on the worker thread.
 */
class LocalShellSession : public QThread
{
    Q_OBJECT

public:
    explicit LocalShellSession(QObject* parent = nullptr);
    ~LocalShellSession() override;

    /** Installed shells; the first one is the default. */
    static QVector<LocalShell> availableShells();

    void connectTo(const QString& program);
    void disconnectFromHost();
    void sendData(const QByteArray& data);
    void resizePty(int cols, int rows);

signals:
    void connected();
    void disconnected();
    void dataReceived(const QByteArray& data);
    void errorOccurred(const QString& message);
    void statusChanged(const QString& status);

protected:
    void run() override;

private:
    struct Pending {
        QByteArray data;
        int cols = 80;
        int rows = 24;
        bool resize = false;
        bool stop = false;
    };
    Pending takePending();
    /** Interrupts the worker's wait after new input, a resize or a stop request. */
    void wake();
    void runAttempt();

    QMutex m_mutex;
    QString m_program;
    QByteArray m_pendingWrite;
    int m_cols = 80;
    int m_rows = 24;
    bool m_resizePending = false;
    bool m_stopRequested = false;
    bool m_restartRequested = false;
    bool m_active = false; // the worker loop still accepts restart requests
#ifdef Q_OS_WIN
    void* m_wakeEvent = nullptr;
#else
    int m_wakePipe[2] = {-1, -1};
#endif
};
