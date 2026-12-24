#pragma once

#include <QByteArray>
#include <QString>

/**
 * SSH server keys the user has accepted, one per host and port, kept in `known_hosts`
 * next to the vault. Lines look like OpenSSH's: `[host]:port key-type base64-key`.
 * All functions are thread-safe.
 */
namespace HostKeyStore {

struct Key {
    QByteArray type;   // e.g. "ssh-ed25519"
    QByteArray base64; // public key blob

    bool isEmpty() const { return base64.isEmpty(); }
    /** OpenSSH style: "SHA256:..." */
    QString fingerprint() const;
};

enum class Status {
    Trusted, // same key as the one accepted before
    Unknown, // nothing stored for this host
    Changed, // a different key is stored
    Error    // the store could not be read, so nothing can be said about the key
};

QString filePath();

/** `storedOut` receives the previously accepted key, if there is one. */
Status check(const QString& host, int port, const Key& offered,
             Key* storedOut = nullptr, QString* errorOut = nullptr);

/**
 * Accept `key`, replacing the one stored for this host. If it cannot be written to
 * disk it stays accepted until the application ends and false is returned.
 */
bool trust(const QString& host, int port, const Key& key, QString* errorOut = nullptr);

} // namespace HostKeyStore
