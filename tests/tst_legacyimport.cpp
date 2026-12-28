#include "app/LegacyImport.h"
#include "db/Database.h"
#include "domain/AttachmentCodec.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using namespace kl;
using namespace kl::legacyimport;

namespace {
const auto taskId = QStringLiteral("00000000-0000-0000-0000-000000000001");
const auto attachmentId = QStringLiteral("00000000-0000-0000-0000-000000000002");
const auto attachmentName = attachmentcodec::attachmentRelativePath(attachmentId, QStringLiteral("txt"));
const QByteArray attachmentContent("import fixture attachment\n");

struct Paths {
    QTemporaryDir root;
    QString oldDir() const { return root.path() + QStringLiteral("/old"); }
    QString newDir() const { return root.path() + QStringLiteral("/new"); }
    QString oldDb() const { return oldDir() + QStringLiteral("/kylinlist.db"); }
    QString newDb() const { return newDir() + QStringLiteral("/kylinmemo.db"); }
    QString oldLock() const { return oldDir() + QStringLiteral("/.kylinlist.lock"); }
    QString oldAttachments() const { return oldDir() + QStringLiteral("/attachments"); }
    QString newAttachments() const { return newDir() + QStringLiteral("/attachments"); }
    bool noStage() const {
        return QDir(root.path()).entryList({QStringLiteral(".kylinmemo-import-*")}, QDir::Dirs | QDir::Hidden).isEmpty();
    }
};

class Connection {
public:
    explicit Connection(const QString &path)
        : name(QUuid::createUuid().toString()), db(QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name)) {
        db.setDatabaseName(path);
    }
    ~Connection() {
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
    }
    const QString name;
    QSqlDatabase db;
};

bool run(const QSqlDatabase &db, const QString &sql)
{
    QSqlQuery q(db);
    if (q.exec(sql)) return true;
    qWarning() << q.lastError().text() << sql;
    return false;
}

QVariant scalar(const QSqlDatabase &db, const QString &sql)
{
    QSqlQuery q(db);
    return q.exec(sql) && q.next() ? q.value(0) : QVariant();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

bool insertTask(const QSqlDatabase &db, const QString &title)
{
    return run(db, QStringLiteral("INSERT INTO entities(id,kind,title,list_id,created_at_utc_ms,updated_at_utc_ms) "
        "SELECT '%1','task','%2',id,1700000000000,1700000000000 FROM lists WHERE is_inbox=1").arg(taskId, title));
}

bool insertAttachment(const QSqlDatabase &db)
{
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(attachmentContent, QCryptographicHash::Sha256).toHex());
    return run(db, QStringLiteral("INSERT INTO attachments(id,entity_id,original_name,relative_path,mime,size,sha256,is_image,"
        "created_at_utc_ms) VALUES('%1','%2','fixture.txt','%3','text/plain',%4,'%5',0,1700000000000)")
        .arg(attachmentId, taskId, attachmentName).arg(attachmentContent.size()).arg(hash));
}

struct Ddl { QString name; QString sql; };

// Generate complete synthetic historical schema shapes using the inverse of
// Database's additive changes. No real profile, runtime ALTER DROP COLUMN or
// recent SQLite features are needed.
bool seed(const Paths &p, int version, bool withAttachment = false)
{
    if (!p.root.isValid() || !QDir().mkdir(p.oldDir())) return false;
    const QString model = p.root.path() + QStringLiteral("/model.db");
    auto &database = Database::instance();
    if (!database.openAt(model)) return false;
    QVector<Ddl> schema;
    {
        QSqlQuery objects(database.connection());
        if (!objects.exec(QStringLiteral("SELECT name,sql FROM sqlite_master WHERE sql IS NOT NULL ORDER BY rowid"))) {
            objects = QSqlQuery();
            database.close();
            return false;
        }
        while (objects.next()) schema.push_back({objects.value(0).toString(), objects.value(1).toString()});
    }
    database.close();
    Connection c(p.oldDb());
    if (!c.db.open()) return false;
    for (auto item : schema) {
        if (item.name == QLatin1String("prevent_inbox_archive") && version == 5) continue;
        const auto omit = [&item](const QString &column) {
            // These historical columns in the canonical DDL have no comma in
            // their definitions. archived_at is removed before the inbox trigger.
            item.sql.remove(QRegularExpression(QStringLiteral("\\b") + column + QStringLiteral(" [^,]+,")));
        };
        if (item.name == QLatin1String("lists")) {
            if (version == 5) {
                omit(QStringLiteral("icon"));
                omit(QStringLiteral("color"));
                omit(QStringLiteral("archived_at_utc_ms"));
            }
            if (version <= 8)
                item.sql.remove(QStringLiteral("pinned INTEGER NOT NULL DEFAULT 0 CHECK(pinned IN (0,1)),"));
        } else if (item.name == QLatin1String("folders") && version <= 6) {
            omit(QStringLiteral("icon"));
        } else if (item.name == QLatin1String("entities")) {
            if (version <= 9) omit(QStringLiteral("pinned_order"));
            if (version <= 8) {
                omit(QStringLiteral("recurrence_cycle"));
                item.sql.remove(QStringLiteral("continuous_reminder INTEGER NOT NULL DEFAULT 0 CHECK(continuous_reminder IN (0,1)),"));
            }
            if (version <= 7) omit(QStringLiteral("all_day_end_date"));
        } else if (item.name == QLatin1String("reminder_deliveries") && version <= 8) {
            omit(QStringLiteral("acknowledged_at_utc_ms"));
        } else if (item.name == QLatin1String("recurrence_series") && version <= 8) {
            item.sql.remove(QStringLiteral(" OR rrule LIKE 'NAME=FORGETTINGCURVE;CYCLE=%'"));
        } else if (item.name == QLatin1String("desktop_notes") && version <= 9) {
            item.sql.replace(QStringLiteral("BETWEEN 0 AND 11"), QStringLiteral("BETWEEN 0 AND 5"));
        }
        if (!run(c.db, item.sql)) return false;
    }
    const QString inbox = QStringLiteral("00000000-0000-0000-0000-000000000010");
    return run(c.db, QStringLiteral("PRAGMA application_id=%1").arg(Database::applicationId()))
        && run(c.db, QStringLiteral("PRAGMA user_version=%1").arg(version))
        && run(c.db, QStringLiteral("INSERT INTO lists(id,name,is_inbox,created_at_utc_ms,updated_at_utc_ms) "
                       "VALUES('%1','Inbox',1,1700000000000,1700000000000)").arg(inbox))
        && run(c.db, QStringLiteral("INSERT INTO local_meta(key,value) VALUES('inbox_list_id','%1'),"
                       "('installation_id','00000000-0000-0000-0000-000000000011'),"
                       "('device_id','00000000-0000-0000-0000-000000000012'),('default_timezone','Asia/Shanghai')").arg(inbox))
        && insertTask(c.db, QStringLiteral("Legacy task")) && (!withAttachment || insertAttachment(c.db));
}
} // namespace

class LegacyImportTest : public QObject {
    Q_OBJECT
private slots:
    void legacyDefaultPath()
    {
#ifdef Q_OS_WIN
        const auto oldApp = QCoreApplication::applicationName();
        const auto oldOrg = QCoreApplication::organizationName();
        QCoreApplication::setApplicationName(QStringLiteral("kylinlist"));
        QCoreApplication::setOrganizationName(QStringLiteral("kylinlist"));
        const QString expected = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        QCoreApplication::setApplicationName(oldApp);
        QCoreApplication::setOrganizationName(oldOrg);
        QCOMPARE(sourcePath(), expected);
#else
        QCOMPARE(sourcePath(), QDir::homePath() + QStringLiteral("/.local/share/kylinlist"));
#endif
    }

    void startupDecision()
    {
        Paths p;
        QVERIFY(p.root.isValid());
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), false, false), StartupAction::Continue);
        QVERIFY(QDir().mkpath(p.oldDir()));
        QVERIFY(writeFile(p.oldDir() + QStringLiteral("/notes.db"), "not KylinList mainline"));
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), false, false), StartupAction::Continue);
        QVERIFY(writeFile(p.oldDb(), "fixture"));
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), false, false), StartupAction::Ask);
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), false, true), StartupAction::Defer);
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), true, false), StartupAction::Continue);
        QVERIFY(!QFileInfo::exists(p.newDir()));
        QVERIFY(QDir().mkdir(p.newDir()));
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), false, false), StartupAction::Ask);
        QVERIFY(writeFile(p.newDir() + QStringLiteral("/.already-in-use"), "keep"));
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), false, false), StartupAction::Continue);
        QCOMPARE(importData(p.oldDir(), p.newDir()), Result::Failed);
        QCOMPARE(readFile(p.newDir() + QStringLiteral("/.already-in-use")), QByteArray("keep"));
        QVERIFY(!QFileInfo::exists(p.newDb()));
    }

    void importVersions_data()
    {
        QTest::addColumn<int>("version");
        for (int version : {5, 6, 7, 8, 9, 11}) QTest::newRow(qPrintable(QString::number(version))) << version;
    }

    void importVersions()
    {
        QFETCH(int, version);
        Paths p;
        QVERIFY(seed(p, version, true));
        const QByteArray original = readFile(p.oldDb());
        QVERIFY(!original.isEmpty());
        QVERIFY(QDir().mkpath(p.oldAttachments() + QStringLiteral("/nested/empty")));
        QVERIFY(writeFile(p.oldAttachments() + QLatin1Char('/') + attachmentName, attachmentContent));
        QVERIFY(writeFile(p.oldAttachments() + QStringLiteral("/nested/.extra"), QByteArray("orphan\0file", 11)));
        QVERIFY(writeFile(p.oldDir() + QStringLiteral("/settings.ini"), "do not copy"));
        if (version % 2) QVERIFY(QDir().mkdir(p.newDir()));
        QString error;
        const auto result = importData(p.oldDir(), p.newDir(), &error);
        QVERIFY2(result == Result::Imported, qPrintable(error));
        const auto published = QDir(p.newDir()).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        QCOMPARE(published, QStringList({QStringLiteral("attachments"), QStringLiteral("kylinmemo.db")}));
        QCOMPARE(readFile(p.oldDb()), original);
        QVERIFY(!QFileInfo::exists(p.oldLock()));
        QVERIFY(p.noStage());
        QCOMPARE(readFile(p.newAttachments() + QLatin1Char('/') + attachmentName), attachmentContent);
        QCOMPARE(readFile(p.newAttachments() + QStringLiteral("/nested/.extra")), QByteArray("orphan\0file", 11));
        QVERIFY(QFileInfo(p.newAttachments() + QStringLiteral("/nested/empty")).isDir());
        Connection c(p.newDb());
        QVERIFY(c.db.open());
        QCOMPARE(scalar(c.db, QStringLiteral("PRAGMA user_version")).toInt(), 11);
        QCOMPARE(scalar(c.db, QStringLiteral("SELECT title FROM entities")).toString(), QStringLiteral("Legacy task"));
        QCOMPARE(scalar(c.db, QStringLiteral("SELECT relative_path FROM attachments")).toString(), attachmentName);
        QCOMPARE(startupAction(p.oldDir(), p.newDir(), false, false), StartupAction::Continue);
        QCOMPARE(importData(p.oldDir(), p.newDir()), Result::Failed);
    }

    void activeAndStaleLock()
    {
        Paths p;
        QVERIFY(seed(p, 11));
        QLockFile old(p.oldLock());
        QVERIFY(old.tryLock(0));
        const QByteArray file = readFile(p.oldLock());
        QCOMPARE(importData(p.oldDir(), p.newDir()), Result::SourceBusy);
        QVERIFY(!QFileInfo::exists(p.newDir()));
        QCOMPARE(readFile(p.oldLock()), file);
        old.unlock();
        const QByteArray stale("0\nnot-a-process\nunknown-host\n");
        QVERIFY(writeFile(p.oldLock(), stale));
        QCOMPARE(importData(p.oldDir(), p.newDir()), Result::SourceBusy);
        QCOMPARE(readFile(p.oldLock()), stale);
        QVERIFY(QFile::remove(p.oldLock()));
        QCOMPARE(importData(p.oldDir(), p.newDir()), Result::Imported);
    }

    void refusedDatabases_data()
    {
        QTest::addColumn<QString>("change");
        QTest::newRow("foreign-id") << QStringLiteral("PRAGMA application_id=9999");
        QTest::newRow("schema-10") << QStringLiteral("PRAGMA user_version=10");
        QTest::newRow("schema-future") << QStringLiteral("PRAGMA user_version=12");
        QTest::newRow("wrong-tables") << QStringLiteral("ALTER TABLE entities RENAME TO mock_entities");
        QTest::newRow("invalid-wal") << QStringLiteral("-wal");
        QTest::newRow("unsafe-rollback-journal") << QStringLiteral("-journal");
        QTest::newRow("plain-file") << QStringLiteral("plain");
        QTest::newRow("uninitialized-db") << QStringLiteral("empty");
    }

    void refusedDatabases()
    {
        QFETCH(QString, change);
        Paths p;
        QVERIFY(seed(p, 11));
        const QByteArray bad("invalid recovery sidecar");
        if (change.startsWith(QLatin1Char('-'))) QVERIFY(writeFile(p.oldDb() + change, bad));
        else if (change == QLatin1String("empty")) QVERIFY(writeFile(p.oldDb(), QByteArray()));
        else if (change == QLatin1String("plain")) QVERIFY(writeFile(p.oldDb(), bad));
        else {
            Connection c(p.oldDb());
            QVERIFY(c.db.open());
            QVERIFY(run(c.db, change));
        }
        const QByteArray original = readFile(p.oldDb());
        QString error;
        QCOMPARE(importData(p.oldDir(), p.newDir(), &error), Result::Failed);
        QVERIFY(!error.isEmpty());
        if (change == QLatin1String("PRAGMA user_version=10")) QVERIFY(error.contains(QStringLiteral("schema 10")));
        QCOMPARE(readFile(p.oldDb()), original);
        if (change.startsWith(QLatin1Char('-'))) QCOMPARE(readFile(p.oldDb() + change), bad);
        QVERIFY(!QFileInfo::exists(p.newDir()));
        QVERIFY(!QFileInfo::exists(p.oldLock()));
        QVERIFY(p.noStage());
    }

    void attachmentsAndCancellation()
    {
        Paths p;
        QVERIFY(seed(p, 11, true));
        QString error;
        QCOMPARE(importData(p.oldDir(), p.newDir(), &error), Result::Failed);
        QVERIFY(error.contains(QStringLiteral("附件")));
        QVERIFY(!QFileInfo::exists(p.newDir()));
        QVERIFY(p.noStage());
        QVERIFY(QDir().mkdir(p.oldAttachments()));
        const QString file = p.oldAttachments() + QLatin1Char('/') + attachmentName;
        QVERIFY(writeFile(file, QByteArray(attachmentContent.size(), 'X')));
        QCOMPARE(importData(p.oldDir(), p.newDir(), &error), Result::Failed);
        QVERIFY(!QFileInfo::exists(p.newDir()));
        QVERIFY(writeFile(file, attachmentContent));
        int calls = 0;
        QCOMPARE(importData(p.oldDir(), p.newDir(), &error, [&] { return ++calls == 3; }), Result::Cancelled);
        QVERIFY(!QFileInfo::exists(p.newDir()));
        QVERIFY(p.noStage());
        QVERIFY(!QFileInfo::exists(p.oldLock()));
        QCOMPARE(readFile(file), attachmentContent);
        QCOMPARE(importData(p.oldDir(), p.newDir(), &error), Result::Imported);
    }

    void legacyAttachmentFilename()
    {
        Paths p;
        QVERIFY(seed(p, 11, true));
        const QString name = attachmentId + QStringLiteral("_txt"); // pre-dot attachment storage
        {
            Connection c(p.oldDb());
            QVERIFY(c.db.open());
            QVERIFY(run(c.db, QStringLiteral("UPDATE attachments SET relative_path='%1'").arg(name)));
        }
        QVERIFY(QDir().mkdir(p.oldAttachments()));
        QVERIFY(writeFile(p.oldAttachments() + QLatin1Char('/') + name, attachmentContent));
        QCOMPARE(importData(p.oldDir(), p.newDir()), Result::Imported);
        QCOMPARE(readFile(p.newAttachments() + QLatin1Char('/') + name), attachmentContent);
        Connection c(p.newDb());
        QVERIFY(c.db.open());
        QCOMPARE(scalar(c.db, QStringLiteral("SELECT relative_path FROM attachments")).toString(), name);
    }

    void targetAppearsDuringImport()
    {
        Paths p;
        QVERIFY(seed(p, 11));
        const auto result = importData(p.oldDir(), p.newDir(), nullptr, [&] {
            if (!QFileInfo::exists(p.newDir())) {
                QDir().mkdir(p.newDir());
                writeFile(p.newDb(), "must not overwrite");
            }
            return false;
        });
        QCOMPARE(result, Result::Failed);
        QCOMPARE(readFile(p.newDb()), QByteArray("must not overwrite"));
        QVERIFY(p.noStage());
    }

#ifdef Q_OS_WIN
    void publicationSharingBlock_data()
    {
        QTest::addColumn<int>("outcome");
        QTest::newRow("released") << 0;
        QTest::newRow("cancelled") << 1;
        QTest::newRow("target-created") << 2;
    }

    void publicationSharingBlock()
    {
        QFETCH(int, outcome);
        Paths p;
        QVERIFY(seed(p, 6, true));
        const QByteArray original = readFile(p.oldDb());
        QVERIFY(QDir().mkdir(p.oldAttachments()));
        QVERIFY(writeFile(p.oldAttachments() + QLatin1Char('/') + attachmentName, attachmentContent));

        HANDLE blocker = INVALID_HANDLE_VALUE;
        DWORD probeError = ERROR_SUCCESS;
        bool reachedRetry = false;
        bool placedTarget = false;
        int ready = 0;
        QString error;
        const QDir parent(p.root.path());
        const auto result = importData(p.oldDir(), p.newDir(), &error, [&] {
            const auto stages = parent.entryList({QStringLiteral(".kylinmemo-import-*")}, QDir::Dirs | QDir::Hidden);
            if (stages.isEmpty()) return false;
            const QString stage = parent.filePath(stages.first());
            if (!QFileInfo::exists(QDir(stage).filePath(QStringLiteral("attachments/") + attachmentName))) return false;
            // The first callback after the staged attachment is visible checks
            // its content. Hold the directory at the next callback, just before
            // publication, until a failed native rename reaches the retry loop.
            if (++ready == 2) {
                const auto native = QDir::toNativeSeparators(stage);
                blocker = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                if (blocker != INVALID_HANDLE_VALUE) {
                    const auto probe = QDir::toNativeSeparators(parent.filePath(QStringLiteral("native-rename-probe")));
                    if (!MoveFileW(reinterpret_cast<LPCWSTR>(native.utf16()), reinterpret_cast<LPCWSTR>(probe.utf16())))
                        probeError = GetLastError();
                    else
                        MoveFileW(reinterpret_cast<LPCWSTR>(probe.utf16()), reinterpret_cast<LPCWSTR>(native.utf16()));
                }
            } else if (ready == 3 && blocker != INVALID_HANDLE_VALUE) {
                reachedRetry = true;
                CloseHandle(blocker);
                blocker = INVALID_HANDLE_VALUE;
                if (outcome == 2)
                    placedTarget = QDir().mkdir(p.newDir()) && writeFile(p.newDb(), "concurrent target");
                return outcome == 1;
            }
            return false;
        });
        if (blocker != INVALID_HANDLE_VALUE) CloseHandle(blocker);
        QVERIFY2(probeError == ERROR_ACCESS_DENIED || probeError == ERROR_SHARING_VIOLATION,
                 qPrintable(QStringLiteral("Expected Win32 rename to be blocked; got %1").arg(probeError)));
        QVERIFY2(reachedRetry, qPrintable(error));
        QCOMPARE(readFile(p.oldDb()), original);
        QVERIFY(!QFileInfo::exists(p.oldLock()));
        QVERIFY(p.noStage());
        if (outcome == 0) {
            QVERIFY2(result == Result::Imported, qPrintable(error));
            QCOMPARE(readFile(p.newAttachments() + QLatin1Char('/') + attachmentName), attachmentContent);
        } else if (outcome == 1) {
            QCOMPARE(result, Result::Cancelled);
            QVERIFY(!QFileInfo::exists(p.newDir()));
        } else {
            QVERIFY(placedTarget);
            QCOMPARE(result, Result::Failed);
            QCOMPARE(readFile(p.newDb()), QByteArray("concurrent target"));
        }
    }
#endif

    void rejectsLinks()
    {
        Paths p;
        QVERIFY(seed(p, 11));
        const auto outside = p.root.path() + QStringLiteral("/outside");
        const auto hidden = outside + QStringLiteral("/untouched");
        QVERIFY(QDir().mkdir(outside));
        QVERIFY(writeFile(hidden, "original"));
        const QString link = p.oldAttachments() + QStringLiteral("/directory-link");
        QVERIFY(QDir().mkdir(p.oldAttachments()));
#ifdef Q_OS_WIN
        const int code = QProcess::execute(QStringLiteral("cmd.exe"), {QStringLiteral("/d"), QStringLiteral("/c"),
            QStringLiteral("mklink"), QStringLiteral("/J"), QDir::toNativeSeparators(link), QDir::toNativeSeparators(outside)});
        QVERIFY(code == 0);
#else
        QVERIFY(QFile::link(outside, link));
#endif
        const auto result = importData(p.oldDir(), p.newDir());
#ifdef Q_OS_WIN
        QVERIFY(QDir().rmdir(link));
#else
        QVERIFY(QFile::remove(link));
        // A dangling link is not an absent source or a file to ignore.
        QVERIFY(QFile::link(outside + QStringLiteral("/absent"), link));
        QCOMPARE(importData(p.oldDir(), p.newDir()), Result::Failed);
        QVERIFY(QFile::remove(link));
#endif
        QCOMPARE(result, Result::Failed);
        QCOMPARE(readFile(hidden), QByteArray("original"));
        QVERIFY(!QFileInfo::exists(p.newDir()));
        QVERIFY(p.noStage());
    }

    void recoversCommittedWalWithoutOpeningSource()
    {
        Paths p;
        QVERIFY(seed(p, 11));
        const QString working = p.root.path() + QStringLiteral("/write-fixture.db");
        QVERIFY(QFile::copy(p.oldDb(), working));
        const QString wal = QStringLiteral("-wal"), shm = QStringLiteral("-shm");
        {
            Connection writer(working);
            QVERIFY(writer.db.open());
            QCOMPARE(scalar(writer.db, QStringLiteral("PRAGMA journal_mode=WAL")).toString(), QStringLiteral("wal"));
            QVERIFY(run(writer.db, QStringLiteral("PRAGMA wal_autocheckpoint=0")));
            QVERIFY(run(writer.db, QStringLiteral("UPDATE entities SET title='Only in WAL'")));
            QVERIFY(QFile::remove(p.oldDb()));
            QVERIFY(QFile::copy(working, p.oldDb()));
            QVERIFY(QFile::copy(working + wal, p.oldDb() + wal));
            QVERIFY(QFile::copy(working + shm, p.oldDb() + shm));
        }
        const QByteArray original = readFile(p.oldDb()), originalWal = readFile(p.oldDb() + wal), originalShm = readFile(p.oldDb() + shm);
        QVERIFY(!originalWal.isEmpty());
        QString error;
        const auto result = importData(p.oldDir(), p.newDir(), &error);
        QVERIFY2(result == Result::Imported, qPrintable(error));
        QVERIFY(!QFileInfo::exists(p.newDb() + wal));
        QVERIFY(!QFileInfo::exists(p.newDb() + shm));
        QCOMPARE(readFile(p.oldDb()), original);
        QCOMPARE(readFile(p.oldDb() + wal), originalWal);
        QCOMPARE(readFile(p.oldDb() + shm), originalShm);
        Connection c(p.newDb());
        QVERIFY(c.db.open());
        QCOMPARE(scalar(c.db, QStringLiteral("SELECT title FROM entities")).toString(), QStringLiteral("Only in WAL"));
    }
};

QTEST_GUILESS_MAIN(LegacyImportTest)
#include "tst_legacyimport.moc"
