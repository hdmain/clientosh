#pragma once

#include <QChar>
#include <QString>

/**
 * True when a file name reported by a remote server can be appended to a local
 * directory without ending up anywhere else ("../x", "C:x", alternate streams...).
 */
inline bool isSafeLocalFileName(const QString& name)
{
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) {
        return false;
    }
    for (const QChar ch : name) {
        if (ch == QLatin1Char('/') || ch.isNull()) {
            return false;
        }
#ifdef Q_OS_WIN
        if (ch == QLatin1Char('\\') || ch == QLatin1Char(':')) {
            return false;
        }
#endif
    }
    return true;
}
