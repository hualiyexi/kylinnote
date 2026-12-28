#ifndef KYLINMEMO_SECURERANDOM_H
#define KYLINMEMO_SECURERANDOM_H

#include <QByteArray>
#include <QtGlobal>
#include <cstring>

#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
#include <QRandomGenerator>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <bcrypt.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace kl {

// Returns an empty byte array when the operating-system CSPRNG cannot be read.
// Callers must fail closed; never fall back to qrand() or other predictable PRNGs.
inline QByteArray secureRandomBytes(int count)
{
    if (count <= 0) return QByteArray();
    QByteArray bytes;
    bytes.resize(count);
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    int offset = 0;
    while (offset < count) {
        const quint32 word = QRandomGenerator::system()->generate();
        const int take = qMin(4, count - offset);
        std::memcpy(bytes.data() + offset, &word, static_cast<size_t>(take));
        offset += take;
    }
    return bytes;
#elif defined(Q_OS_WIN)
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(bytes.data()),
                        static_cast<ULONG>(count), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return QByteArray();
    return bytes;
#else
    int flags = O_RDONLY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    const int fd = ::open("/dev/urandom", flags);
    if (fd < 0) return QByteArray();
    int offset = 0;
    while (offset < count) {
        const ssize_t n = ::read(fd, bytes.data() + offset,
                                 static_cast<size_t>(count - offset));
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return QByteArray();
        }
        if (n == 0) {
            ::close(fd);
            return QByteArray();
        }
        offset += static_cast<int>(n);
    }
    ::close(fd);
    return bytes;
#endif
}

// Uniform value in [0, upperBound), or -1 if OS entropy is unavailable.
inline int secureRandomBounded(int upperBound)
{
    if (upperBound <= 0) return -1;
    if (upperBound == 1) return 0;
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    return QRandomGenerator::system()->bounded(static_cast<quint32>(upperBound));
#else
    const quint32 bound = static_cast<quint32>(upperBound);
    const quint32 threshold = (0u - bound) % bound;
    for (;;) {
        const QByteArray bytes = secureRandomBytes(4);
        if (bytes.size() != 4) return -1;
        quint32 value = 0;
        std::memcpy(&value, bytes.constData(), sizeof(value));
        if (value >= threshold) return static_cast<int>(value % bound);
    }
#endif
}

} // namespace kl

#endif // KYLINMEMO_SECURERANDOM_H
