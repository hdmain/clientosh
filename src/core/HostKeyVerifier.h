#pragma once

#include "HostKeyStore.h"

#include <QMutex>
#include <QObject>
#include <QString>
#include <QWaitCondition>

#include <functional>
#include <memory>
#include <vector>

struct ssh_session_struct;
typedef struct ssh_session_struct* ssh_session;

/** A decision the user has to make about a server's key. */
struct HostKeyPrompt {
    quint64 id = 0;
    QString host;
    int port = 22;
    HostKeyStore::Key offered;
    HostKeyStore::Key stored; // set when the key differs from the accepted one

    bool changed() const { return !stored.isEmpty(); }
};

Q_DECLARE_METATYPE(HostKeyPrompt)

/**
 * Checks server keys for every SSH connection the application makes. Connections run on
 * worker threads: the worker sleeps in verify() while the GUI shows the question.
 */
class HostKeyVerifier : public QObject
{
    Q_OBJECT

public:
    static HostKeyVerifier* instance();

    /** Call before ssh_connect(): asks the server for the type of key accepted earlier. */
    static void prepare(ssh_session session, const QString& host, int port);

    /**
     * Call right after ssh_connect(), before sending any credentials.
     * Blocks until the user answers if the key is new or changed; connections waiting
     * for the same key share one question. Not for the GUI thread.
     * @return false when the connection must be dropped.
     */
    bool verify(ssh_session session, const QString& host, int port, QString* errorOut,
                const std::function<bool()>& cancelled = {});

    /** Without a GUI to ask, unaccepted keys are refused. */
    void setInteractive(bool interactive);
    void answer(quint64 id, bool accept);

signals:
    void promptRequested(const HostKeyPrompt& prompt);
    /** Nobody waits for this answer any more. */
    void promptWithdrawn(quint64 id);

private:
    struct Pending {
        HostKeyPrompt prompt;
        int waiters = 0;
        bool answered = false;
        bool accepted = false;
    };

    HostKeyVerifier();

    QMutex m_mutex;
    QWaitCondition m_wake;
    std::vector<std::shared_ptr<Pending>> m_pending;
    quint64 m_nextId = 1;
    bool m_interactive = false;
};
