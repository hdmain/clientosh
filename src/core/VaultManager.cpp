#include "VaultManager.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonValue>
#include <QMutexLocker>
#include <QRandomGenerator>
#include <QRecursiveMutex>
#include <QSaveFile>
#include <QStandardPaths>

#include <cstring>

namespace {

/** Write `blob` to `path` so that a crash or full disk leaves the old file intact. */
bool writeAtomically(const QString& path, const QByteArray& blob)
{
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
#ifndef Q_OS_WIN
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    if (out.write(blob) != blob.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

/**
 * Serializes read-modify-write cycles on dbvault. Many short-lived managers exist,
 * some of them on SSH worker threads.
 */
QRecursiveMutex& vaultMutex()
{
    static QRecursiveMutex mutex;
    return mutex;
}

} // namespace

VaultManager::VaultManager()
{
    m_usingNative = KeyringAdapter::isNativeAvailable();
}

VaultManager::~VaultManager()
{
    if (!m_masterKey.isNull()) {
        std::memset(m_masterKey.data(), 0, size_t(m_masterKey.size()));
        m_masterKey.clear();
    }
}

QString VaultManager::vaultDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    return dir;
}

QString VaultManager::connectsPath()
{
    return vaultDir() + QLatin1String("/connects.json");
}

QString VaultManager::dbvaultPath()
{
    return vaultDir() + QLatin1String("/dbvault");
}

bool VaultManager::connectsExists() const
{
    return QFile::exists(connectsPath());
}

VaultManager::LoadOutcome VaultManager::loadConnectsJson(QByteArray& plainOut)
{
    const QString path = connectsPath();
    if (!QFile::exists(path)) {
        plainOut.clear();
        return LoadOutcome::NotFound;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return LoadOutcome::Corrupt;
    }
    const QByteArray blob = f.readAll();
    try {
        plainOut = CryptoEngine::decrypt(CryptoEngine::deriveMachineBoundKey(), blob);
        return LoadOutcome::Loaded;
    } catch (const CryptoError&) {
        plainOut.clear();
        return LoadOutcome::Corrupt;
    }
}

bool VaultManager::saveConnectsJson(const QByteArray& plain)
{
    QDir().mkpath(vaultDir());
    QByteArray blob;
    try {
        blob = CryptoEngine::encrypt(CryptoEngine::deriveMachineBoundKey(), plain);
    } catch (const CryptoError&) {
        return false;
    }

    return writeAtomically(connectsPath(), blob);
}

bool VaultManager::ensureDbKey()
{
    if (!m_masterKey.isEmpty()) {
        return true;
    }

    // Prefer an existing master key from the keyring.
    QByteArray stored;
    if (KeyringAdapter::retrieve(QStringLiteral("dbvault.master"), stored)
        && stored.size() == CryptoEngine::kKeyBytes) {
        m_masterKey = QByteArray(stored.constData(), stored.size()); // deep copy; wiped below
        std::memset(stored.data(), 0, size_t(stored.size()));
        return true;
    }

    // An existing dbvault can only be read with its original key. Replacing that key
    // because the keyring is locked or missing right now would destroy every secret.
    QString backup;
    if (QFile::exists(dbvaultPath())) {
        if (!m_usingNative) {
            return false;
        }
        // The keyring works but the key is really gone: keep the old file aside.
        backup = dbvaultPath() + QStringLiteral(".unreadable-")
            + QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddHHmmss"));
        if (!QFile::rename(dbvaultPath(), backup)) {
            return false;
        }
    }

    // First launch (or keyring reset): create a fresh master key and persist it.
    QByteArray fresh(CryptoEngine::kKeyBytes, Qt::Uninitialized);
    for (int i = 0; i < fresh.size(); ++i) {
        fresh[i] = char(QRandomGenerator::system()->bounded(256));
    }
    if (!KeyringAdapter::store(QStringLiteral("dbvault.master"), fresh)) {
        std::memset(fresh.data(), 0, size_t(fresh.size()));
        if (!backup.isEmpty()) {
            QFile::rename(backup, dbvaultPath());
        }
        return false;
    }
    m_masterKey = QByteArray(fresh.constData(), fresh.size());
    std::memset(fresh.data(), 0, size_t(fresh.size()));
    return true;
}

bool VaultManager::readDbvault()
{
    const QString path = dbvaultPath();
    if (!QFile::exists(path)) {
        m_dbvault = {};
        return true; // nothing yet — treat as empty vault
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray blob = f.readAll();

    QByteArray plain;
    try {
        plain = CryptoEngine::decrypt(dbKey(), blob);
    } catch (const CryptoError&) {
        return false;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(plain);
    if (doc.isNull() || !doc.isObject()) {
        std::memset(plain.data(), 0, size_t(plain.size()));
        return false;
    }
    m_dbvault = doc.object();
    std::memset(plain.data(), 0, size_t(plain.size()));
    return true;
}

bool VaultManager::persistDbvault()
{
    if (!ensureDbKey()) {
        return false;
    }
    QByteArray plain = QJsonDocument(m_dbvault).toJson(QJsonDocument::Compact);

    QByteArray blob;
    try {
        blob = CryptoEngine::encrypt(dbKey(), plain);
    } catch (const CryptoError&) {
        std::memset(plain.data(), 0, size_t(plain.size()));
        return false;
    }
    std::memset(plain.data(), 0, size_t(plain.size()));

    QDir().mkpath(vaultDir());
    return writeAtomically(dbvaultPath(), blob);
}

bool VaultManager::storeSecret(const QString& profileId, const QString& field,
                               const QByteArray& secret)
{
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return false;
    }
    QJsonObject profile = m_dbvault.value(profileId).toObject();
    const QJsonValue encoded(QString::fromLatin1(secret.toBase64()));
    if (profile.value(field) == encoded) {
        return true;
    }
    profile.insert(field, encoded);
    m_dbvault.insert(profileId, profile);
    return persistDbvault();
}

bool VaultManager::retrieveSecret(const QString& profileId, const QString& field,
                                  QByteArray& secretOut)
{
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return false;
    }
    const QJsonObject profile = m_dbvault.value(profileId).toObject();
    const QString b64 = profile.value(field).toString();
    if (b64.isEmpty()) {
        return false;
    }
    secretOut = QByteArray::fromBase64(b64.toLatin1());
    return true;
}

bool VaultManager::removeSecret(const QString& profileId, const QString& field)
{
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return false;
    }
    QJsonObject profile = m_dbvault.value(profileId).toObject();
    if (!profile.contains(field)) {
        return true;
    }
    profile.remove(field);
    if (profile.isEmpty()) {
        m_dbvault.remove(profileId);
    } else {
        m_dbvault.insert(profileId, profile);
    }
    return persistDbvault();
}

bool VaultManager::removeProfileSecrets(const QString& profileId)
{
    QMutexLocker lock(&vaultMutex());
    if (profileId.isEmpty() || !ensureDbKey() || !readDbvault()) {
        return false;
    }
    if (!m_dbvault.contains(profileId)) {
        return true;
    }
    m_dbvault.remove(profileId);
    return persistDbvault();
}

bool VaultManager::backupUnreadableConnects()
{
    QFile source(connectsPath());
    if (!source.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray digest =
        QCryptographicHash::hash(source.readAll(), QCryptographicHash::Sha256).toHex().left(12);
    source.close();
    const QString backup =
        connectsPath() + QStringLiteral(".unreadable-") + QString::fromLatin1(digest);
    return QFile::exists(backup) || QFile::copy(connectsPath(), backup);
}

// ---- Stored keys (reusable keyring entries) -----------------------------

namespace {
// Reserved top-level key in the dbvault object holding the reusable keys map.
constexpr const char* kStoredKeysNode = "__stored_keys__";
constexpr const char* kNotesNode = "__notes__";
} // namespace

bool VaultManager::storeStoredKey(const StoredKey& key)
{
    if (key.id.trimmed().isEmpty() || key.pem.trimmed().isEmpty()) {
        return false;
    }
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return false;
    }
    QJsonObject keysNode = m_dbvault.value(QLatin1String(kStoredKeysNode)).toObject();
    QJsonObject entry;
    entry.insert(QStringLiteral("name"), key.name);
    entry.insert(QStringLiteral("type"), key.type);
    entry.insert(QStringLiteral("fingerprint"), key.fingerprint);
    entry.insert(QStringLiteral("pem"), QString::fromLatin1(key.pem.toBase64()));
    entry.insert(QStringLiteral("hasPassphrase"), key.hasPassphrase);
    keysNode.insert(key.id, entry);
    m_dbvault.insert(QLatin1String(kStoredKeysNode), keysNode);
    return persistDbvault();
}

bool VaultManager::retrieveStoredKey(const QString& id, StoredKey& keyOut)
{
    if (id.isEmpty()) {
        return false;
    }
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return false;
    }
    const QJsonObject keysNode = m_dbvault.value(QLatin1String(kStoredKeysNode)).toObject();
    const QJsonValue v = keysNode.value(id);
    if (!v.isObject()) {
        return false;
    }
    const QJsonObject entry = v.toObject();
    keyOut.id = id;
    keyOut.name = entry.value(QStringLiteral("name")).toString();
    keyOut.type = entry.value(QStringLiteral("type")).toString();
    keyOut.fingerprint = entry.value(QStringLiteral("fingerprint")).toString();
    keyOut.hasPassphrase = entry.value(QStringLiteral("hasPassphrase")).toBool(false);
    keyOut.pem = QByteArray::fromBase64(entry.value(QStringLiteral("pem")).toString().toLatin1());
    if (keyOut.pem.isEmpty()) {
        return false;
    }
    return true;
}

QVector<StoredKey> VaultManager::listStoredKeys()
{
    QVector<StoredKey> out;
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return out;
    }
    const QJsonObject keysNode = m_dbvault.value(QLatin1String(kStoredKeysNode)).toObject();
    const QStringList ids = keysNode.keys();
    out.reserve(ids.size());
    for (const QString& id : ids) {
        const QJsonObject entry = keysNode.value(id).toObject();
        StoredKey k;
        k.id = id;
        k.name = entry.value(QStringLiteral("name")).toString();
        k.type = entry.value(QStringLiteral("type")).toString();
        k.fingerprint = entry.value(QStringLiteral("fingerprint")).toString();
        k.hasPassphrase = entry.value(QStringLiteral("hasPassphrase")).toBool(false);
        out.push_back(k);
    }
    return out;
}

bool VaultManager::removeStoredKey(const QString& id)
{
    if (id.isEmpty()) {
        return false;
    }
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return false;
    }
    if (!m_dbvault.contains(QLatin1String(kStoredKeysNode))) {
        return removeStoredKeyPassphrase(id);
    }
    QJsonObject keysNode = m_dbvault.value(QLatin1String(kStoredKeysNode)).toObject();
    if (!keysNode.contains(id)) {
        return removeStoredKeyPassphrase(id);
    }
    keysNode.remove(id);
    if (keysNode.isEmpty()) {
        m_dbvault.remove(QLatin1String(kStoredKeysNode));
    } else {
        m_dbvault.insert(QLatin1String(kStoredKeysNode), keysNode);
    }
    const bool removed = persistDbvault();
    if (removed) {
        return removeStoredKeyPassphrase(id);
    }
    return false;
}

namespace {
QString storedKeySecretId(const QString& id)
{
    return QStringLiteral("stored-key/%1").arg(id);
}
}

bool VaultManager::storeStoredKeyPassphrase(const QString& id, const QByteArray& passphrase)
{
    return !id.trimmed().isEmpty()
        && storeSecret(storedKeySecretId(id), QStringLiteral("passphrase"), passphrase);
}

bool VaultManager::retrieveStoredKeyPassphrase(const QString& id, QByteArray& passphraseOut)
{
    return !id.trimmed().isEmpty()
        && retrieveSecret(storedKeySecretId(id), QStringLiteral("passphrase"), passphraseOut);
}

bool VaultManager::removeStoredKeyPassphrase(const QString& id)
{
    return id.trimmed().isEmpty()
        || removeSecret(storedKeySecretId(id), QStringLiteral("passphrase"));
}

bool VaultManager::storeNotesMarkdown(const QString& markdown)
{
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return false;
    }
    QJsonObject notes;
    notes.insert(QStringLiteral("markdown"), markdown);
    m_dbvault.insert(QLatin1String(kNotesNode), notes);
    return persistDbvault();
}

QString VaultManager::retrieveNotesMarkdown()
{
    QMutexLocker lock(&vaultMutex());
    if (!ensureDbKey() || !readDbvault()) {
        return {};
    }
    const QJsonValue v = m_dbvault.value(QLatin1String(kNotesNode));
    if (!v.isObject()) {
        return {};
    }
    return v.toObject().value(QStringLiteral("markdown")).toString();
}
