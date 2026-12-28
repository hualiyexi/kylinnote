#ifndef KYLINMEMO_QTCOMPAT_H
#define KYLINMEMO_QTCOMPAT_H

#include <QtGlobal>
#include <QString>

namespace kl {

// QString::fromLocal8Bit(qgetenv(...)) equivalent of Qt 5.10's
// qEnvironmentVariable(), kept in an explicit namespace so older Qt releases
// can use the same call sites without defining Qt public symbols.
inline QString envString(const char *varName)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    return qEnvironmentVariable(varName);
#else
    return QString::fromLocal8Bit(qgetenv(varName));
#endif
}

inline bool envIsEmpty(const char *varName)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    return qEnvironmentVariableIsEmpty(varName);
#else
    return qgetenv(varName).isEmpty();
#endif
}

} // namespace kl

#endif // KYLINMEMO_QTCOMPAT_H
