#include "LegacyImport.h"

#include "AttachmentStore.h"
#include "Common.h"
#include "db/Database.h"
#include "db/TaskRepository.h"

#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSaveFile>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QVariant>
#include <QtEndian>

#include <fcntl.h>
#ifdef Q_OS_WIN
#include <QDebug>
#include <QThread>
#include <io.h>
#include <qt_windows.h>
#else
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kl {
namespace legacyimport {
namespace {

const auto oldDbName = QStringLiteral("kylinlist.db");
const auto newDbName = QStringLiteral("kylinmemo.db");
const auto oldLockName = QStringLiteral(".kylinlist.lock");
const auto attachmentsName = QStringLiteral("attachments");
const QDir::Filters allEntries = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;

enum class Entry { Absent, File, Directory, Unsafe };

// QFileInfo::isSymLink() in Qt 5.12 misses NTFS junctions. Also distinguish an
// inaccessible path from an absent one, and reject special files and dangling links.
Entry entry(const QString &path)
{
#ifdef Q_OS_WIN
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? Entry::Absent : Entry::Unsafe;
    }
    if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) return Entry::Unsafe;
    return attributes & FILE_ATTRIBUTE_DIRECTORY ? Entry::Directory : Entry::File;
#else
    struct stat info;
    if (::lstat(QFile::encodeName(path).constData(), &info) != 0)
        return errno == ENOENT ? Entry::Absent : Entry::Unsafe;
    if (S_ISDIR(info.st_mode)) return Entry::Directory;
    if (S_ISREG(info.st_mode)) return Entry::File;
    return Entry::Unsafe;
#endif
}

// Open the source leaf without resolving a link even if it changes between
// enumeration and open. Nonblocking lets us reject a swapped-in FIFO safely.
bool openSource(QFile &file)
{
#ifdef Q_OS_WIN
    const QString path = QDir::toNativeSeparators(file.fileName());
    const HANDLE handle = CreateFileW(reinterpret_cast<const wchar_t *>(path.utf16()), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info)
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(handle);
        return false;
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (fd < 0) {
        CloseHandle(handle);
        return false;
    }
    if (file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) return true;
    _close(fd);
#else
    const int fd = ::open(QFile::encodeName(file.fileName()).constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat info;
    if (::fstat(fd, &info) == 0 && S_ISREG(info.st_mode)
        && file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) return true;
    ::close(fd);
#endif
    return false;
}

bool readableDir(const QString &path)
{
    const QFileInfo info(path);
    return info.isReadable()
#ifndef Q_OS_WIN
        && info.isExecutable()
#endif
        ;
}

bool pristine(const QString &target)
{
    if (target.isEmpty()) return false;
    switch (entry(target)) {
    case Entry::Absent:
        return true;
    case Entry::Directory:
        return readableDir(target) && QDir(target).entryList(allEntries).isEmpty();
    default:
        return false;
    }
}

bool sourceCandidate(const QString &source)
{
    if (source.isEmpty()) return false;
    const Entry root = entry(source);
    // Do not traverse a redirected/unreadable legacy root. Still let users decide
    // rather than initializing a new database while a legacy source may exist.
    return root == Entry::Unsafe || (root == Entry::Directory
        && (!readableDir(source) || entry(QDir(source).filePath(oldDbName)) != Entry::Absent));
}

// SQLite intentionally ignores an invalid WAL header. Refuse a non-empty
// invalid WAL rather than silently importing an older main-file snapshot.
bool validWal(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    if (file.size() == 0) return true;
    const QByteArray header = file.read(32);
    if (header.size() != 32) return false;
    const auto *bytes = reinterpret_cast<const uchar *>(header.constData());
    const quint32 magic = qFromBigEndian<quint32>(bytes);
    const quint32 pageSize = qFromBigEndian<quint32>(bytes + 8);
    if ((magic != 0x377f0682 && magic != 0x377f0683)
        || qFromBigEndian<quint32>(bytes + 4) != 3007000
        || pageSize < 512 || pageSize > 65536 || (pageSize & (pageSize - 1))) return false;
    quint32 first = 0, second = 0;
    const auto word = [magic](const uchar *p) {
        return magic == 0x377f0682 ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
    };
    for (int i = 0; i < 24; i += 8) {
        first += word(bytes + i) + second;
        second += word(bytes + i + 4) + first;
    }
    return first == qFromBigEndian<quint32>(bytes + 24)
        && second == qFromBigEndian<quint32>(bytes + 28);
}

class Import
{
public:
    Import(QString *error, const std::function<bool()> &cancelled)
        : m_error(error), m_cancelled(cancelled) {}

    Result run(const QString &source, const QString &target)
    {
        if (m_error) m_error->clear();
        if (!pristine(target)) return stop(QStringLiteral("麒麟备忘录的数据目录不是空目录，未执行导入。"));
        if (!sourceCandidate(source) || entry(source) != Entry::Directory || !readableDir(source))
            return stop(QStringLiteral("无法读取麒麟清单数据目录，或目录是链接。"));

        const QDir oldDir(source);
        const QString oldDb = oldDir.filePath(oldDbName);
        if (entry(oldDb) != Entry::File) return stop(QStringLiteral("旧数据库缺失，或不是普通文件。"));
        const QString oldLock = oldDir.filePath(oldLockName);
        // Never reclaim an existing old lock, even if it looks stale. Acquire
        // the same lock as KylinList to also prevent it starting during import.
        QLockFile lock(oldLock);
        lock.setStaleLockTime(0);
        if (entry(oldLock) != Entry::Absent || !lock.tryLock(0)) {
            if (entry(oldLock) != Entry::Absent || lock.error() == QLockFile::LockFailedError) {
                fail(QStringLiteral("麒麟清单可能仍在运行，或存在旧锁。请完全退出麒麟清单；若是异常退出，请先重新启动旧程序，再正常退出。"));
                return Result::SourceBusy;
            }
            return stop(QStringLiteral("无法取得麒麟清单的数据锁。请检查旧数据目录权限。"));
        }

        const QFileInfo destination(target);
        QDir parent = destination.absoluteDir();
        if (!parent.exists() && !QDir().mkpath(parent.absolutePath()))
            return stop(QStringLiteral("无法创建麒麟备忘录的数据目录上级。"));
        QTemporaryDir stage(parent.filePath(QStringLiteral(".kylinmemo-import-XXXXXX")));
        if (!stage.isValid()) return stop(QStringLiteral("无法创建导入暂存目录。"));
        const QDir copy(stage.path());
        const QString stagedDb = copy.filePath(newDbName);
        if (!copyFile(oldDb, stagedDb)) return m_result;
        // SQLite never opens the old path: opening may modify or delete its
        // recovery files. Replay committed WAL pages on the copy; SHM is rebuilt.
        const QString wal = QStringLiteral("-wal");
        const QString journal = oldDb + QStringLiteral("-journal");
        const Entry journalEntry = entry(journal);
        if (journalEntry != Entry::Absent && (journalEntry != Entry::File || QFileInfo(journal).size() != 0))
            return stop(QStringLiteral("旧数据库有回滚日志。请先用原版本打开旧数据库并正常退出，再重试。"));
        const Entry shm = entry(oldDb + QStringLiteral("-shm"));
        if (shm != Entry::Absent && shm != Entry::File)
            return stop(QStringLiteral("旧数据库的共享内存文件不是普通文件。"));
        if (entry(oldDb + wal) != Entry::Absent) {
            if (!copyFile(oldDb + wal, stagedDb + wal)) return m_result;
            if (!validWal(stagedDb + wal))
                return stop(QStringLiteral("旧数据库的 WAL 无法验证。请先用原版本打开旧数据库并正常退出，再重试。"));
        }
        EntitySnapshot snapshot;
        if (!validate(stagedDb, &snapshot)) return m_result;

        const QString oldAttachments = oldDir.filePath(attachmentsName);
        if (entry(oldAttachments) != Entry::Absent && !copyTree(oldAttachments, copy.filePath(attachmentsName)))
            return m_result;
        // Rows already marked missing/corrupt are preserved as-is. Fail if
        // any file expected to be available is missing or inconsistent.
        const AttachmentStore attachments(stage.path());
        for (const Attachment &attachment : snapshot.attachments) {
            if (cancel()) return m_result;
            if (attachment.localState != AttachmentFileState::Available) continue;
            QByteArray content;
            if (!attachments.readContent(attachment, &content, nullptr))
                return stop(QStringLiteral("旧数据库中有可用附件，但对应文件缺失、无法读取或校验失败。"));
        }
        if (cancel()) return m_result;
        if (!pristine(target)) return stop(QStringLiteral("麒麟备忘录的数据目录已不为空，未执行导入。"));
        // Some platforms cannot rename over an existing empty directory.
        // Remove only an empty directory, never recursively, at the commit point.
        const bool wasEmpty = entry(target) == Entry::Directory;
        if (wasEmpty && !parent.rmdir(destination.fileName()))
            return stop(QStringLiteral("无法使用已有的空数据目录。已有文件没有被覆盖。"));
        if (!publish(parent, copy.dirName(), destination.fileName())) {
            if (wasEmpty) parent.mkdir(destination.fileName());
            return m_result;
        }
        stage.setAutoRemove(false);
        return Result::Imported;
    }

private:
    bool fail(const QString &message)
    {
        if (m_error) *m_error = message;
        m_result = Result::Failed;
        return false;
    }

    Result stop(const QString &message) { fail(message); return m_result; }

    bool cancel()
    {
        if (!m_cancelled || !m_cancelled()) return false;
        m_result = Result::Cancelled;
        return true;
    }

    // QDir::rename is non-const on Qt 5.5.
    bool publish(QDir &parent, const QString &stageName, const QString &targetName)
    {
#ifdef Q_OS_WIN
        const QString target = parent.filePath(targetName);
        const auto from = QDir::toNativeSeparators(parent.filePath(stageName));
        const auto to = QDir::toNativeSeparators(target);
        // Do not let Windows replace an existing target or copy across volumes.
        // An open directory/file without delete sharing can delay this rename
        // (including ERROR_ACCESS_DENIED). Retry only that move, never copying
        // again or releasing the old app's lock. Keep cancellation responsive.
        const int waits[] = {20, 40, 80, 160, 250, 250, 250, 250};
        DWORD error;
        for (int attempt = 0; ; ++attempt) {
            if (MoveFileW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16())))
                return true;
            error = GetLastError();
            const bool sharing = error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION
                || error == ERROR_ACCESS_DENIED;
            if (!sharing || attempt == int(sizeof(waits) / sizeof(waits[0])) || entry(target) != Entry::Absent)
                break;
            if (attempt == 0) qDebug() << "Waiting to publish legacy import; Win32 error" << error;
            for (int remaining = waits[attempt]; remaining > 0; remaining -= 25) {
                if (cancel()) return false;
                QThread::msleep(qMin(25, remaining));
            }
            if (cancel()) return false;
        }
        return fail(QStringLiteral("无法发布导入数据（Windows 错误 %1）。已有文件没有被覆盖。").arg(error));
#else
        // QDir::rename does not copy a directory on failure.
        if (parent.rename(stageName, targetName)) return true;
        return fail(QStringLiteral("无法发布导入数据。已有文件没有被覆盖。"));
#endif
    }

    bool copyFile(const QString &source, const QString &target)
    {
        if (cancel()) return false;
        if (entry(source) != Entry::File) return fail(QStringLiteral("旧数据含有链接或非普通文件。"));
        QFile in(source);
        QSaveFile out(target);
        out.setDirectWriteFallback(false);
        if (!openSource(in) || !out.open(QIODevice::WriteOnly))
            return fail(QStringLiteral("无法读取旧文件或创建导入暂存文件。"));
        const qint64 size = in.size();
        qint64 copied = 0;
        QByteArray buffer(256 * 1024, '\0');
        while (copied < size) {
            if (cancel()) return false;
            const qint64 count = in.read(buffer.data(), qMin<qint64>(buffer.size(), size - copied));
            if (count <= 0 || out.write(buffer.constData(), count) != count)
                return fail(QStringLiteral("复制旧文件失败。请检查文件权限和可用磁盘空间。"));
            copied += count;
        }
        if (entry(source) != Entry::File || in.size() != size || !out.commit())
            return fail(QStringLiteral("旧文件在复制时发生变化，或暂存文件写入失败。"));
        return true;
    }

    bool copyTree(const QString &source, const QString &target)
    {
        if (cancel()) return false;
        if (entry(source) != Entry::Directory || !readableDir(source) || !QDir().mkdir(target))
            return fail(QStringLiteral("旧附件目录不可读、包含链接，或无法创建暂存目录。"));
        const QDir from(source), to(target);
        for (const QString &name : from.entryList(allEntries)) {
            const QString path = from.filePath(name), copyPath = to.filePath(name);
            if (entry(path) == Entry::Directory) {
                if (!copyTree(path, copyPath)) return false;
            } else if (!copyFile(path, copyPath)) return false;
        }
        return true;
    }

    bool validate(const QString &path, EntitySnapshot *snapshot)
    {
        if (cancel()) return false;
        // Database::openAt also accepts a brand-new empty database. Explicitly
        // exclude it and foreign formats here, on the recovered copy only.
        const QString probe = QStringLiteral("legacy_import_probe");
        int version = 0, application = 0;
        bool identified = false;
        {
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), probe);
            db.setDatabaseName(path);
            if (db.open()) {
                QSqlQuery q(db);
                if (q.exec(QStringLiteral("PRAGMA application_id")) && q.next()) {
                    application = q.value(0).toInt();
                    if (q.exec(QStringLiteral("PRAGMA user_version")) && q.next()) {
                        version = q.value(0).toInt();
                        identified = true;
                    }
                }
            }
        }
        QSqlDatabase::removeDatabase(probe);
        if (!identified || application != Database::applicationId() || version == 0)
            return fail(QStringLiteral("旧数据库损坏，或不是可识别的麒麟清单主线数据库。旧数据没有被修改，请保留旧目录并使用原版本检查。"));
        if (cancel()) return false;
        auto &db = Database::instance();
        if (db.isOpen()) return fail(QStringLiteral("无法在数据已打开时导入。"));
        QString dbError;
        if (!db.openAt(path, &dbError))
            return fail(dbError + QStringLiteral("。旧数据没有被修改，请保留旧目录并使用原版本。"));
        bool valid;
        {
            QSqlQuery q(db.connection());
            valid = q.exec(QStringLiteral("PRAGMA quick_check")) && q.next()
                && q.value(0).toString() == QLatin1String("ok") && !q.next()
                && q.exec(QStringLiteral("PRAGMA foreign_key_check")) && !q.next()
                && TaskRepository(db.connection()).load(snapshot, &dbError);
            // Checkpoint into a self-contained database before publication;
            // changing out of WAL mode fails if the checkpoint cannot finish.
            if (valid)
                valid = q.exec(QStringLiteral("PRAGMA synchronous=FULL"))
                    && q.exec(QStringLiteral("PRAGMA journal_mode=DELETE")) && q.next()
                    && q.value(0).toString() == QLatin1String("delete");
        }
        db.close();
        return valid || fail(QStringLiteral("旧数据库校验失败，或无法保存导入后的数据库。"));
    }

    QString *m_error;
    const std::function<bool()> &m_cancelled;
    Result m_result = Result::Failed;
};

} // namespace

QString sourcePath()
{
#ifdef Q_OS_WIN
    // AppLocalDataLocation appends organization/application (both were
    // kylinlist in HEAD). Query the same platform base without changing names.
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return base.isEmpty() ? QString() : QDir(base).filePath(QStringLiteral("kylinlist/kylinlist"));
#else
    return QDir::homePath() + QStringLiteral("/.local/share/kylinlist");
#endif
}

StartupAction startupAction(const QString &source, const QString &target, bool isolated, bool background)
{
    if (isolated || !pristine(target) || !sourceCandidate(source)) return StartupAction::Continue;
    return background ? StartupAction::Defer : StartupAction::Ask;
}

Result importData(const QString &source, const QString &target, QString *error,
                  const std::function<bool()> &cancelled)
{
    return Import(error, cancelled).run(source, target);
}

} // namespace legacyimport
} // namespace kl
