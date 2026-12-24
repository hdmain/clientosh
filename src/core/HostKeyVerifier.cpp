#include "HostKeyVerifier.h"

#include <libssh/libssh.h>

#include <QList>
#include <QMutexLocker>

#include <algorithm>

namespace {

HostKeyStore::Key serverKey(ssh_session session, QString* errorOut)
{
    HostKeyStore::Key result;
    ssh_key key = nullptr;
    if (ssh_get_server_publickey(session, &key) != SSH_OK || !key) {
        *errorOut = QStringLiteral("the server did not present a host key");
        return result;
    }
    char* base64 = nullptr;
    if (ssh_pki_export_pubkey_base64(key, &base64) == SSH_OK && base64) {
        result.base64 = QByteArray(base64);
        result.type = QByteArray(ssh_key_type_to_char(ssh_key_type(key)));
        ssh_string_free_char(base64);
    } else {
        *errorOut = QStringLiteral("the server's host key could not be read");
    }
    ssh_key_free(key);
    return result;
}

} // namespace

HostKeyVerifier::HostKeyVerifier()
{
    qRegisterMetaType<HostKeyPrompt>("HostKeyPrompt");
}

HostKeyVerifier* HostKeyVerifier::instance()
{
    // Never destroyed: a connection stuck in the network may outlive the window.
    static auto* verifier = new HostKeyVerifier;
    return verifier;
}

void HostKeyVerifier::prepare(ssh_session session, const QString& host, int port)
{
    HostKeyStore::Key stored;
    HostKeyStore::check(host, port, {}, &stored);
    if (stored.isEmpty()) {
        return;
    }

    // Servers usually have several keys. Without this a library update that prefers
    // another type would look like a changed key.
    QList<QByteArray> algorithms = {"ssh-ed25519", "ecdsa-sha2-nistp521", "ecdsa-sha2-nistp384",
                                    "ecdsa-sha2-nistp256", "rsa-sha2-512", "rsa-sha2-256"};
    const QList<QByteArray> preferred = stored.type == "ssh-rsa"
        ? QList<QByteArray>{"rsa-sha2-512", "rsa-sha2-256"}
        : QList<QByteArray>{stored.type};
    if (!algorithms.contains(preferred.first())) {
        return;
    }
    for (const QByteArray& algorithm : preferred) {
        algorithms.removeAll(algorithm);
    }
    algorithms = preferred + algorithms;
    ssh_options_set(session, SSH_OPTIONS_HOSTKEYS, algorithms.join(',').constData());
}

bool HostKeyVerifier::verify(ssh_session session, const QString& host, int port,
                             QString* errorOut, const std::function<bool()>& cancelled)
{
    QString error;
    const auto fail = [&](const QString& message) {
        if (errorOut) {
            *errorOut = message;
        }
        return false;
    };

    HostKeyPrompt prompt;
    prompt.host = host.trimmed();
    prompt.port = port;
    prompt.offered = serverKey(session, &error);
    if (prompt.offered.isEmpty()) {
        return fail(error);
    }

    std::shared_ptr<Pending> pending;
    QMutexLocker lock(&m_mutex);
    // Checked under the lock, so an answer given meanwhile is not asked for again.
    switch (HostKeyStore::check(host, port, prompt.offered, &prompt.stored, &error)) {
    case HostKeyStore::Status::Trusted:
        return true;
    case HostKeyStore::Status::Error:
        return fail(QStringLiteral("host key check failed: %1").arg(error));
    case HostKeyStore::Status::Unknown:
    case HostKeyStore::Status::Changed:
        break;
    }

    const QString refused = prompt.changed()
        ? QStringLiteral("the host key of %1:%2 has CHANGED and was not accepted (%3)")
              .arg(prompt.host).arg(port).arg(prompt.offered.fingerprint())
        : QStringLiteral("the host key of %1:%2 was not accepted (%3)")
              .arg(prompt.host).arg(port).arg(prompt.offered.fingerprint());
    if (!m_interactive) {
        return fail(refused);
    }

    for (const auto& other : m_pending) {
        if (!other->answered && other->prompt.port == port
            && other->prompt.host.compare(prompt.host, Qt::CaseInsensitive) == 0
            && other->prompt.offered.base64 == prompt.offered.base64) {
            pending = other;
            break;
        }
    }
    if (!pending) {
        pending = std::make_shared<Pending>();
        prompt.id = m_nextId++;
        pending->prompt = prompt;
        m_pending.push_back(pending);
        emit promptRequested(prompt); // queued to the GUI thread
    }

    ++pending->waiters;
    while (!pending->answered) {
        if (cancelled && cancelled()) {
            break;
        }
        m_wake.wait(&m_mutex, 100);
    }
    --pending->waiters;

    if (!pending->answered) {
        if (pending->waiters == 0) {
            m_pending.erase(std::remove(m_pending.begin(), m_pending.end(), pending),
                            m_pending.end());
            emit promptWithdrawn(pending->prompt.id);
        }
        return fail(QStringLiteral("cancelled"));
    }
    return pending->accepted ? true : fail(refused);
}

void HostKeyVerifier::setInteractive(bool interactive)
{
    QMutexLocker lock(&m_mutex);
    m_interactive = interactive;
    if (!interactive) {
        for (const auto& pending : m_pending) {
            pending->answered = true;
        }
        m_pending.clear();
        m_wake.wakeAll();
    }
}

void HostKeyVerifier::answer(quint64 id, bool accept)
{
    QMutexLocker lock(&m_mutex);
    const auto it = std::find_if(m_pending.begin(), m_pending.end(),
                                 [id](const auto& pending) { return pending->prompt.id == id; });
    if (it == m_pending.end()) {
        return;
    }
    const auto pending = *it;
    m_pending.erase(it);
    if (accept) {
        QString error;
        if (!HostKeyStore::trust(pending->prompt.host, pending->prompt.port,
                                 pending->prompt.offered, &error)) {
            qWarning("host key accepted for this run only: %s", qPrintable(error));
        }
    }
    pending->accepted = accept;
    pending->answered = true;
    m_wake.wakeAll();
}
