#include "SyncConfig.h"

#include "SyncKey.h"
#include "KeyringAdapter.h"

#include <QSettings>
#include <QString>
#include <QUuid>
#include <QtGlobal>

namespace {

const char* kEnabled = "sync/enabled";
const char* kSyncKey = "sync/syncKey";
const char* kGistDesc = "sync/gistDescription";
const char* kPollInterval = "sync/pollIntervalSec";
const char* kLastRev = "sync/lastKnownRev";
const char* kDeviceId = "sync/deviceId";
const char* kUnsynced = "sync/unsyncedChanges";

/** Keyring entry holding the portable sync key (data key + GitHub token). */
QString syncKeyEntry()
{
    return QStringLiteral("sync.key");
}

// The keyring can be slow (a helper process on Linux), and the UI asks often.
bool s_keyLoaded = false;
QString s_keyText;

inline QString tokenKeyName(const QString& uuidHex)
{
    return KeyringAdapter::servicePrefix() + QStringLiteral(".sync.token.") + uuidHex;
}

} // namespace

namespace SyncConfig {

bool enabled()
{
    return QSettings().value(QLatin1String(kEnabled), false).toBool();
}

void setEnabled(bool on)
{
    QSettings s;
    s.setValue(QLatin1String(kEnabled), on);
    s.sync();
}

QString syncKeyText()
{
    if (s_keyLoaded) {
        return s_keyText;
    }
    // Older versions kept the key, including the GitHub token, in the plain INI.
    const QString legacy = QSettings().value(QLatin1String(kSyncKey), QString()).toString();
    if (!legacy.isEmpty()) {
        setSyncKeyText(legacy);
        return s_keyText;
    }
    QByteArray data;
    if (KeyringAdapter::retrieve(syncKeyEntry(), data)) {
        s_keyText = QString::fromUtf8(data);
        data.fill('\0');
    }
    s_keyLoaded = true;
    return s_keyText;
}

void setSyncKeyText(const QString& text)
{
    if (s_keyLoaded && s_keyText == text) {
        return;
    }
    s_keyText = text;
    s_keyLoaded = true;

    bool secured = false;
    if (text.isEmpty()) {
        KeyringAdapter::remove(syncKeyEntry());
        secured = true;
    } else {
        QByteArray check;
        const QByteArray utf8 = text.toUtf8();
        secured = KeyringAdapter::store(syncKeyEntry(), utf8)
            && KeyringAdapter::retrieve(syncKeyEntry(), check) && check == utf8;
    }
    QSettings s;
    if (secured) {
        s.remove(QLatin1String(kSyncKey));
    } else {
        // Losing the key would make the synchronized data unreadable.
        s.setValue(QLatin1String(kSyncKey), text);
    }
    s.sync();
}

bool hasUnsyncedChanges()
{
    return QSettings().value(QLatin1String(kUnsynced), false).toBool();
}

void setHasUnsyncedChanges(bool unsynced)
{
    QSettings s;
    s.setValue(QLatin1String(kUnsynced), unsynced);
    s.sync();
}

SyncKey syncKey()
{
    return SyncKeyCodec::decode(syncKeyText());
}

QString gistDescription()
{
    return QSettings().value(QLatin1String(kGistDesc), QString()).toString();
}

void setGistDescription(const QString& text)
{
    QSettings s;
    s.setValue(QLatin1String(kGistDesc), text);
    s.sync();
}

int pollIntervalSec()
{
    return qBound(10, QSettings().value(QLatin1String(kPollInterval), 60).toInt(), 3600);
}

void setPollIntervalSec(int seconds)
{
    QSettings s;
    s.setValue(QLatin1String(kPollInterval), qBound(10, seconds, 3600));
    s.sync();
}

int lastKnownRev()
{
    return QSettings().value(QLatin1String(kLastRev), 0).toInt();
}

void setLastKnownRev(int rev)
{
    QSettings s;
    s.setValue(QLatin1String(kLastRev), rev);
    s.sync();
}

QString deviceId()
{
    QSettings s;
    QString id = s.value(QLatin1String(kDeviceId)).toString().trimmed();
    if (id.isEmpty()) {
        id = QStringLiteral("device-%1").arg(
            QUuid::createUuid().toString(QUuid::WithoutBraces).left(10));
        s.setValue(QLatin1String(kDeviceId), id);
        s.sync();
    }
    return id;
}

void storeToken(const QString& uuidHex, const QString& token)
{
    KeyringAdapter::store(tokenKeyName(uuidHex), token.toUtf8());
}

QString loadToken(const QString& uuidHex)
{
    QByteArray data;
    if (KeyringAdapter::retrieve(tokenKeyName(uuidHex), data)) {
        const QString token = QString::fromUtf8(data);
        data.fill('\0');
        return token;
    }
    return QString();
}

void clearToken(const QString& uuidHex)
{
    KeyringAdapter::remove(tokenKeyName(uuidHex));
}

} // namespace SyncConfig
