#include "db/Database.h"
#include "db/TaskRepository.h"
#include "domain/BackupCodec.h"
#include "domain/EntityCodec.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using namespace kl;

namespace {

int connectionCounter = 0;

QString localValue(const EntitySnapshot &snapshot, const QString &key)
{
    for (const LocalMeta &meta : snapshot.localMeta)
        if (meta.key == key) return meta.value;
    return QString();
}

qint64 pinnedOrderOf(const EntitySnapshot &snapshot, const QString &id)
{
    for (const StoredEntity &stored : snapshot.entities)
        if (stored.entity.id == id) return stored.entity.pinnedOrder;
    return -1;
}

bool seed(const QString &path, const QStringList &statements)
{
    const QString name = QStringLiteral("storage_seed_%1").arg(++connectionCounter);
    bool ok = true;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        ok = db.open();
        for (const QString &statement : statements) {
            if (!ok) break;
            QSqlQuery query(db);
            ok = query.exec(statement);
            if (!ok) qWarning() << query.lastError().text();
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
}

QVariant inspectAt(const QString &path, const QString &sql)
{
    const QString name = QStringLiteral("storage_inspect_%1").arg(++connectionCounter);
    QVariant value;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec(sql) && query.next()) value = query.value(0);
            else qWarning() << query.lastError().text();
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return value;
}

QList<QVariantMap> inspectRowsAt(const QString &path, const QString &sql)
{
    const QString name = QStringLiteral("storage_rows_%1").arg(++connectionCounter);
    QList<QVariantMap> rows;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec(sql)) {
                while (query.next()) {
                    QVariantMap row;
                    const QSqlRecord record = query.record();
                    for (int i = 0; i < record.count(); ++i)
                        row.insert(record.fieldName(i).toLower(), query.value(i));
                    rows.append(row);
                }
            } else {
                qWarning() << query.lastError().text();
            }
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return rows;
}

QVariant scalar(const QString &sql)
{
    QSqlQuery query(Database::instance().connection());
    if (query.exec(sql) && query.next()) return query.value(0);
    qWarning() << sql << query.lastError().text();
    return QVariant();
}

QList<QVariantMap> tableInfo(const QString &table)
{
    QList<QVariantMap> rows;
    QSqlQuery query(Database::instance().connection());
    if (!query.exec(QStringLiteral("PRAGMA table_info('%1')").arg(table))) return rows;
    while (query.next()) {
        QVariantMap row;
        const QSqlRecord record = query.record();
        for (int i = 0; i < record.count(); ++i)
            row.insert(record.fieldName(i).toLower(), query.value(i));
        rows.append(row);
    }
    return rows;
}

bool hasColumn(const QList<QVariantMap> &columns, const QString &name)
{
    for (const QVariantMap &row : columns)
        if (row.value(QStringLiteral("name")).toString() == name) return true;
    return false;
}

QStringList v5SchemaStatements(const QString &inboxId, const QString &now)
{
    QStringList statements;
    const char *const ddl[] = {
        "CREATE TABLE folders("
        "id TEXT PRIMARY KEY,name TEXT NOT NULL CHECK(length(trim(name))>0),"
        "sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0))",
        "CREATE TABLE lists("
        "id TEXT PRIMARY KEY,folder_id TEXT,kind TEXT NOT NULL DEFAULT 'task' CHECK(kind IN ('task','note')),"
        "name TEXT NOT NULL CHECK(length(trim(name))>0),is_inbox INTEGER NOT NULL DEFAULT 0 CHECK(is_inbox IN (0,1)),"
        "sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "FOREIGN KEY(folder_id) REFERENCES folders(id) ON DELETE RESTRICT)",
        "CREATE TABLE sections("
        "id TEXT PRIMARY KEY,list_id TEXT NOT NULL,name TEXT NOT NULL CHECK(length(trim(name))>0),"
        "sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "FOREIGN KEY(list_id) REFERENCES lists(id) ON DELETE CASCADE)",
        "CREATE TABLE recurrence_series("
        "id TEXT PRIMARY KEY,rrule TEXT NOT NULL CHECK(rrule LIKE 'FREQ=%'),anchor_day INTEGER NOT NULL DEFAULT 0 CHECK(anchor_day BETWEEN 0 AND 31),"
        "timezone TEXT NOT NULL DEFAULT 'Asia/Shanghai',dtstart_utc_ms INTEGER,dtstart_date TEXT,"
        "created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),"
        "server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0))",
        "CREATE TABLE entities("
        "id TEXT PRIMARY KEY,kind TEXT NOT NULL CHECK(kind IN ('task','note')),"
        "title TEXT NOT NULL CHECK(length(trim(title))>0),body_markdown TEXT NOT NULL DEFAULT '',"
        "folder_id TEXT,list_id TEXT NOT NULL,section_id TEXT,parent_id TEXT,"
        "sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),"
        "status TEXT NOT NULL DEFAULT 'active' CHECK(status IN ('active','completed','abandoned')),"
        "deleted_at_utc_ms INTEGER,start_at_utc_ms INTEGER,due_at_utc_ms INTEGER,all_day_date TEXT,"
        "timezone TEXT NOT NULL DEFAULT 'Asia/Shanghai',recurrence_series_id TEXT,occurrence_key TEXT,"
        "priority INTEGER NOT NULL DEFAULT 0 CHECK(priority BETWEEN 0 AND 3),pinned_at_utc_ms INTEGER,"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,completed_at_utc_ms INTEGER,abandoned_at_utc_ms INTEGER,"
        "UNIQUE(id,kind),CHECK(kind='task' OR parent_id IS NULL),CHECK(parent_id IS NULL OR parent_id<>id),"
        "CHECK((status='completed')=(completed_at_utc_ms IS NOT NULL)),"
        "CHECK((status='abandoned')=(abandoned_at_utc_ms IS NOT NULL)),"
        "CHECK((recurrence_series_id IS NULL)=(occurrence_key IS NULL)),UNIQUE(recurrence_series_id,occurrence_key),"
        "FOREIGN KEY(folder_id) REFERENCES folders(id) ON DELETE RESTRICT,"
        "FOREIGN KEY(list_id) REFERENCES lists(id) ON DELETE RESTRICT,"
        "FOREIGN KEY(section_id) REFERENCES sections(id) ON DELETE RESTRICT,"
        "FOREIGN KEY(parent_id,kind) REFERENCES entities(id,kind) ON DELETE CASCADE,"
        "FOREIGN KEY(recurrence_series_id) REFERENCES recurrence_series(id) ON DELETE RESTRICT)",
        "CREATE TABLE recurrence_links("
        "id TEXT PRIMARY KEY,source_id TEXT NOT NULL UNIQUE REFERENCES entities(id) ON DELETE CASCADE,"
        "next_id TEXT UNIQUE REFERENCES entities(id) ON DELETE SET NULL,next_revision INTEGER NOT NULL CHECK(next_revision>0),"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0))",
        "CREATE TABLE checklist_items("
        "id TEXT PRIMARY KEY,entity_id TEXT NOT NULL,text TEXT NOT NULL DEFAULT '',done INTEGER NOT NULL DEFAULT 0 CHECK(done IN (0,1)),"
        "sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "FOREIGN KEY(entity_id) REFERENCES entities(id) ON DELETE CASCADE)",
        "CREATE TABLE tags("
        "id TEXT PRIMARY KEY,name TEXT NOT NULL CHECK(length(trim(name))>0),normalized_name TEXT NOT NULL,color TEXT NOT NULL DEFAULT '',"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "UNIQUE(normalized_name))",
        "CREATE TABLE entity_tags("
        "id TEXT PRIMARY KEY,entity_id TEXT NOT NULL,tag_id TEXT NOT NULL,revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),"
        "server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),UNIQUE(entity_id,tag_id),"
        "FOREIGN KEY(entity_id) REFERENCES entities(id) ON DELETE CASCADE,"
        "FOREIGN KEY(tag_id) REFERENCES tags(id) ON DELETE CASCADE)",
        "CREATE TABLE reminders("
        "id TEXT PRIMARY KEY,entity_id TEXT NOT NULL,trigger_at_utc_ms INTEGER NOT NULL,sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),"
        "created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),"
        "server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "FOREIGN KEY(entity_id) REFERENCES entities(id) ON DELETE CASCADE)",
        "CREATE TABLE reminder_deliveries("
        "reminder_id TEXT NOT NULL REFERENCES reminders(id) ON DELETE CASCADE,installation_id TEXT NOT NULL,"
        "scheduled_at_utc_ms INTEGER NOT NULL,delivered_at_utc_ms INTEGER NOT NULL,PRIMARY KEY(reminder_id,installation_id))",
        "CREATE TABLE attachments("
        "id TEXT PRIMARY KEY,entity_id TEXT NOT NULL,original_name TEXT NOT NULL,relative_path TEXT NOT NULL UNIQUE,mime TEXT NOT NULL,"
        "size INTEGER NOT NULL CHECK(size>0 AND size<=2097152),sha256 TEXT NOT NULL CHECK(length(sha256)=64),"
        "is_image INTEGER NOT NULL CHECK(is_image IN (0,1)),local_state TEXT NOT NULL DEFAULT 'available' CHECK(local_state IN ('available','missing','corrupt')),"
        "created_at_utc_ms INTEGER NOT NULL,verified_at_utc_ms INTEGER,sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "FOREIGN KEY(entity_id) REFERENCES entities(id) ON DELETE CASCADE)",
        "CREATE TABLE desktop_notes("
        "id TEXT PRIMARY KEY,entity_id TEXT NOT NULL REFERENCES entities(id) ON DELETE CASCADE,device_id TEXT NOT NULL,"
        "color INTEGER NOT NULL DEFAULT 0 CHECK(color BETWEEN 0 AND 5),geometry TEXT NOT NULL DEFAULT '',z_order INTEGER NOT NULL DEFAULT 0,"
        "layer INTEGER NOT NULL DEFAULT 1 CHECK(layer BETWEEN 0 AND 2),open INTEGER NOT NULL DEFAULT 0 CHECK(open IN (0,1)),"
        "created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,UNIQUE(entity_id,device_id))",
        "CREATE TABLE sync_bindings("
        "id TEXT PRIMARY KEY,entity_type TEXT NOT NULL,entity_id TEXT NOT NULL,remote_id TEXT NOT NULL,updated_at_utc_ms INTEGER NOT NULL,"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0),"
        "UNIQUE(entity_type,entity_id),UNIQUE(entity_type,remote_id))",
        "CREATE TABLE view_defs("
        "id TEXT PRIMARY KEY,name TEXT NOT NULL CHECK(length(trim(name))>0),spec_json TEXT NOT NULL,"
        "sort_order INTEGER NOT NULL DEFAULT 0 CHECK(sort_order>=0),created_at_utc_ms INTEGER NOT NULL,updated_at_utc_ms INTEGER NOT NULL,"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),server_revision INTEGER NOT NULL DEFAULT 0 CHECK(server_revision>=0))",
        "CREATE TABLE local_meta(key TEXT PRIMARY KEY,value TEXT NOT NULL)",
        "CREATE TABLE tombstones("
        "id TEXT PRIMARY KEY,entity_type TEXT NOT NULL,entity_id TEXT NOT NULL,deleted_at_utc_ms INTEGER NOT NULL,"
        "UNIQUE(entity_type,entity_id))",
        "CREATE TABLE outbox("
        "id TEXT PRIMARY KEY,batch_id TEXT NOT NULL,base_server_revision INTEGER NOT NULL DEFAULT 0 CHECK(base_server_revision>=0),"
        "entity_type TEXT NOT NULL,entity_id TEXT NOT NULL,operation TEXT NOT NULL CHECK(operation IN ('upsert','delete')),"
        "payload_json TEXT NOT NULL DEFAULT '{}',created_at_utc_ms INTEGER NOT NULL)",
        "CREATE TABLE entity_events("
        "id TEXT PRIMARY KEY,entity_id TEXT NOT NULL,entity_kind TEXT NOT NULL CHECK(entity_kind IN ('task','note')),"
        "entity_title TEXT NOT NULL,batch_id TEXT NOT NULL,"
        "type TEXT NOT NULL CHECK(type IN ('created','changed','kind_changed','trashed','restored','deleted',"
        "'attachment_added','attachment_removed','reminder_added','reminder_removed')),"
        "field TEXT NOT NULL DEFAULT '',old_value TEXT,new_value TEXT,occurred_at_utc_ms INTEGER NOT NULL)",
        "CREATE UNIQUE INDEX idx_one_inbox ON lists(is_inbox) WHERE is_inbox=1",
        "CREATE TRIGGER prevent_inbox_delete BEFORE DELETE ON lists WHEN OLD.is_inbox=1 BEGIN SELECT RAISE(ABORT,'inbox is permanent'); END",
        "CREATE TRIGGER prevent_inbox_unset BEFORE UPDATE OF is_inbox ON lists WHEN OLD.is_inbox=1 AND NEW.is_inbox<>1 BEGIN SELECT RAISE(ABORT,'inbox is permanent'); END",
        "CREATE INDEX idx_lists_folder ON lists(folder_id,sort_order)",
        "CREATE INDEX idx_sections_list ON sections(list_id,sort_order)",
        "CREATE INDEX idx_entities_list ON entities(list_id,section_id)",
        "CREATE INDEX idx_entities_parent ON entities(parent_id)",
        "CREATE INDEX idx_entities_due ON entities(kind,status,due_at_utc_ms)",
        "CREATE INDEX idx_entities_trash ON entities(deleted_at_utc_ms)",
        "CREATE INDEX idx_entities_pinned ON entities(pinned_at_utc_ms) WHERE pinned_at_utc_ms IS NOT NULL",
        "CREATE UNIQUE INDEX idx_entity_occurrence ON entities(recurrence_series_id,occurrence_key) WHERE recurrence_series_id IS NOT NULL",
        "CREATE INDEX idx_checklist_entity ON checklist_items(entity_id,sort_order)",
        "CREATE INDEX idx_reminders_due ON reminders(trigger_at_utc_ms,entity_id)",
        "CREATE INDEX idx_deliveries_install ON reminder_deliveries(installation_id,scheduled_at_utc_ms)",
        "CREATE INDEX idx_attachments_entity ON attachments(entity_id,sort_order)",
        "CREATE INDEX idx_desktop_device ON desktop_notes(device_id,entity_id)",
        "CREATE INDEX idx_view_defs_order ON view_defs(sort_order,id)",
        "CREATE INDEX idx_tombstones_entity ON tombstones(entity_type,entity_id)",
        "CREATE INDEX idx_outbox_batch ON outbox(batch_id,base_server_revision,id)",
        "CREATE INDEX idx_events_entity ON entity_events(entity_id,occurred_at_utc_ms)"
    };
    for (const char *sql : ddl) statements.append(QString::fromUtf8(sql));
    statements.append(QStringLiteral("INSERT INTO lists(id,folder_id,kind,name,is_inbox,sort_order,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1',NULL,'task','收集箱',1,0,%2,%2)").arg(inboxId, now));
    statements.append(QStringLiteral("INSERT INTO local_meta(key,value) VALUES('installation_id','%1')").arg(newUuid()));
    statements.append(QStringLiteral("INSERT INTO local_meta(key,value) VALUES('device_id','%1')").arg(newUuid()));
    statements.append(QStringLiteral("INSERT INTO local_meta(key,value) VALUES('signed_in','0')"));
    statements.append(QStringLiteral("INSERT INTO local_meta(key,value) VALUES('default_timezone','Asia/Shanghai')"));
    statements.append(QStringLiteral("INSERT INTO local_meta(key,value) VALUES('inbox_list_id','%1')").arg(inboxId));
    statements.append(QStringLiteral("INSERT INTO local_meta(key,value) VALUES('schema_created_at_utc_ms','%1')").arg(now));
    statements.append(QStringLiteral("INSERT INTO local_meta(key,value) VALUES('sync_base_server_revision','0')"));
    statements.append(QStringLiteral("PRAGMA user_version=5"));
    statements.append(QStringLiteral("PRAGMA application_id=%1").arg(Database::applicationId()));
    return statements;
}

QStringList v9SchemaStatements(const QString &inboxId, const QString &now)
{
    QStringList statements = v5SchemaStatements(inboxId, now);
    statements.removeAll(QStringLiteral("PRAGMA user_version=5"));
    statements.append(QStringLiteral("ALTER TABLE lists ADD COLUMN icon TEXT NOT NULL DEFAULT '' CHECK(length(icon)<=16)"));
    statements.append(QStringLiteral("ALTER TABLE lists ADD COLUMN color TEXT NOT NULL DEFAULT '' "
                                     "CHECK(color='' OR color GLOB '#[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]')"));
    statements.append(QStringLiteral("ALTER TABLE lists ADD COLUMN archived_at_utc_ms INTEGER NOT NULL DEFAULT 0 CHECK(archived_at_utc_ms>=0)"));
    statements.append(QStringLiteral("CREATE TRIGGER prevent_inbox_archive BEFORE UPDATE OF archived_at_utc_ms ON lists "
                                     "WHEN OLD.is_inbox=1 AND NEW.archived_at_utc_ms<>0 BEGIN SELECT RAISE(ABORT,'inbox is permanent'); END"));
    statements.append(QStringLiteral("ALTER TABLE folders ADD COLUMN icon TEXT NOT NULL DEFAULT '' CHECK(length(icon)<=16)"));
    statements.append(QStringLiteral("ALTER TABLE entities ADD COLUMN all_day_end_date TEXT"));
    statements.append(QStringLiteral("ALTER TABLE lists ADD COLUMN pinned INTEGER NOT NULL DEFAULT 0 CHECK(pinned IN (0,1))"));
    statements.append(QStringLiteral("ALTER TABLE entities ADD COLUMN continuous_reminder INTEGER NOT NULL DEFAULT 0 CHECK(continuous_reminder IN (0,1))"));
    statements.append(QStringLiteral("ALTER TABLE entities ADD COLUMN recurrence_cycle INTEGER NOT NULL DEFAULT 0 CHECK(recurrence_cycle>=0)"));
    statements.append(QStringLiteral("ALTER TABLE reminder_deliveries ADD COLUMN acknowledged_at_utc_ms INTEGER"));
    statements.append(QStringLiteral("PRAGMA user_version=9"));
    return statements;
}

QJsonObject entityBackupObject(const QJsonObject &root, const QString &id)
{
    for (const QJsonValue &value : root.value(QStringLiteral("entities")).toArray())
        if (value.toObject().value(QStringLiteral("id")).toString() == id) return value.toObject();
    return QJsonObject();
}

} // namespace

class StorageV11Tests : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void freshSchemaPinnedOrderAndCas();
    void migratesV5ToV11();
    void migratesV9ToV11();
    void v9MigrationFailureRollsBack();
    void rejectsLegacyV10AndFuture();
    void backupPinnedOrderV6AndOldCompatibility();

private:
    QString dbPath() const { return QDir(m_directory->path()).filePath(QStringLiteral("kylinmemo.db")); }
    std::unique_ptr<QTemporaryDir> m_directory;
};

void StorageV11Tests::init()
{
    m_directory.reset(new QTemporaryDir());
    QVERIFY(m_directory->isValid());
}

void StorageV11Tests::cleanup()
{
    Database::instance().close();
    m_directory.reset();
}

void StorageV11Tests::freshSchemaPinnedOrderAndCas()
{
    QString error;
    QVERIFY2(Database::instance().openAt(dbPath(), &error), qPrintable(error));
    QCOMPARE(Database::schemaVersion(), 11);
    QCOMPARE(scalar(QStringLiteral("PRAGMA user_version")).toInt(), 11);
    QCOMPARE(scalar(QStringLiteral("PRAGMA application_id")).toInt(), Database::applicationId());
    QCOMPARE(scalar(QStringLiteral("PRAGMA journal_mode")).toString().toLower(), QStringLiteral("wal"));
    QVERIFY(tableInfo(QStringLiteral("entities")).size() > 0);
    QVERIFY(hasColumn(tableInfo(QStringLiteral("entities")), QStringLiteral("pinned_order")));
    for (const QVariantMap &column : tableInfo(QStringLiteral("entities"))) {
        if (column.value(QStringLiteral("name")).toString() == QStringLiteral("pinned_order")) {
            QCOMPARE(column.value(QStringLiteral("notnull")).toInt(), 1);
            QCOMPARE(column.value(QStringLiteral("dflt_value")).toString(), QStringLiteral("0"));
            QCOMPARE(column.value(QStringLiteral("type")).toString().toUpper(), QStringLiteral("INTEGER"));
        }
    }
    const QString notesSql = scalar(QStringLiteral("SELECT sql FROM sqlite_master WHERE type='table' AND name='desktop_notes'")).toString();
    QVERIFY2(notesSql.contains(QStringLiteral("color BETWEEN 0 AND 11")), qPrintable(notesSql));
    QVERIFY2(ColorCount >= 12, "NoteColor must expose colors 0..11");
    for (int color = 0; color < 12; ++color)
        QCOMPARE(colorToInt(colorFromInt(color)), color);
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name='idx_desktop_device'")).toInt(), 1);
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name='idx_desktop_device' AND tbl_name='desktop_notes'")).toInt(), 1);
    {
        QSqlQuery check(Database::instance().connection());
        QVERIFY(check.exec(QStringLiteral("PRAGMA foreign_key_check")));
        QVERIFY(!check.next());
    }

    TaskRepository repository(Database::instance().connection());
    EntitySnapshot snapshot;
    QVERIFY2(repository.load(&snapshot, &error), qPrintable(error));
    const QString inboxId = localValue(snapshot, QStringLiteral("inbox_list_id"));
    const QString deviceId = localValue(snapshot, QStringLiteral("device_id"));
    QVERIFY(isUuid(inboxId));
    QVERIFY(isUuid(deviceId));

    Entity task;
    task.id = newUuid();
    task.kind = EntityKind::Task;
    task.title = QStringLiteral("置顶排序任务");
    task.listId = inboxId;
    task.timeZone = defaultTimeZone();
    task.createdAt = utcNow();
    task.updatedAt = task.createdAt;
    task.pinnedAt = task.createdAt;
    task.pinnedOrder = 42;
    const QString id = task.id;

    StoredEntity stored;
    stored.entity = task;
    EntityChanges changes;
    changes.saves.append(stored);
    EntitySnapshot after;
    QVERIFY2(repository.apply(&changes, &after, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(after, id), qint64(42));
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_order FROM entities WHERE id='%1'").arg(id)).toLongLong(), qint64(42));

    EntitySnapshot reloaded;
    QVERIFY2(repository.load(&reloaded, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(reloaded, id), qint64(42));

    StoredEntity current;
    bool found = false;
    for (const StoredEntity &candidate : reloaded.entities)
        if (candidate.entity.id == id) { current = candidate; found = true; }
    QVERIFY(found);
    QCOMPARE(current.revision, qint64(1));

    StoredEntity changed = current;
    changed.entity.pinnedOrder = 7;
    changed.entity.updatedAt = utcNow();
    EntityChanges updateChanges;
    updateChanges.saves.append(changed);
    EntitySnapshot updatedSnapshot;
    QVERIFY2(repository.apply(&updateChanges, &updatedSnapshot, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(updatedSnapshot, id), qint64(7));
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_order FROM entities WHERE id='%1'").arg(id)).toLongLong(), qint64(7));
    QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(id)).toLongLong(), qint64(2));

    StoredEntity stale = current;
    stale.entity.pinnedOrder = 9;
    EntityChanges staleChanges;
    staleChanges.saves.append(stale);
    EntitySnapshot ignored;
    QVERIFY(!repository.apply(&staleChanges, &ignored, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_order FROM entities WHERE id='%1'").arg(id)).toLongLong(), qint64(7));
    QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(id)).toLongLong(), qint64(2));

    EntitySnapshot converted;
    QVERIFY2(repository.convertKind(id, EntityKind::Note, &converted, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(converted, id), qint64(7));
    QVERIFY2(repository.convertKind(id, EntityKind::Task, &converted, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(converted, id), qint64(7));

    {
        QSqlQuery negative(Database::instance().connection());
        QVERIFY(!negative.exec(QStringLiteral("UPDATE entities SET pinned_order=-1 WHERE id='%1'").arg(id)));
    }

    // desktop_notes 色号 0..11：旧 ID 0..5 与新 6..11 均可写，12 被 CHECK 拒绝。
    {
        QSqlQuery accepted(Database::instance().connection());
        accepted.prepare(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                        "VALUES(?,?,?,?,?,?,?,?,?,?)"));
        accepted.addBindValue(newUuid()); accepted.addBindValue(id); accepted.addBindValue(newUuid());
        accepted.addBindValue(11); accepted.addBindValue(QStringLiteral("1,2,300,200")); accepted.addBindValue(2);
        accepted.addBindValue(1); accepted.addBindValue(1); accepted.addBindValue(1000); accepted.addBindValue(1000);
        QVERIFY2(accepted.exec(), qPrintable(accepted.lastError().text()));
    }
    {
        QSqlQuery rejected(Database::instance().connection());
        rejected.prepare(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                        "VALUES(?,?,?,?,?,?,?,?,?,?)"));
        rejected.addBindValue(newUuid()); rejected.addBindValue(id); rejected.addBindValue(newUuid());
        rejected.addBindValue(12); rejected.addBindValue(QStringLiteral("")); rejected.addBindValue(0);
        rejected.addBindValue(1); rejected.addBindValue(0); rejected.addBindValue(1000); rejected.addBindValue(1000);
        QVERIFY(!rejected.exec());
    }
    {
        QSqlQuery cleanupNotes(Database::instance().connection());
        QVERIFY(cleanupNotes.exec(QStringLiteral("DELETE FROM desktop_notes WHERE entity_id='%1'").arg(id)));
    }

    {
        DesktopNote note;
        note.id = newUuid();
        note.entityId = id;
        note.deviceId = deviceId;
        note.color = static_cast<NoteColor>(11);
        note.geometry = QRect(1, 2, 300, 200);
        note.zOrder = 4;
        note.layer = NoteLayer::OnTop;
        note.open = true;
        note.createdAt = utcNow();
        note.updatedAt = note.createdAt;
        EntityChanges noteChanges;
        noteChanges.desktopNoteSaves.append(note);
        EntitySnapshot noteSnapshot;
        QVERIFY2(repository.apply(&noteChanges, &noteSnapshot, &error), qPrintable(error));
        bool sawEleven = false;
        for (const DesktopNote &row : noteSnapshot.desktopNotes)
            if (row.id == note.id && colorToInt(row.color) == 11) sawEleven = true;
        QVERIFY(sawEleven);
        EntitySnapshot noted;
        QVERIFY2(repository.load(&noted, &error), qPrintable(error));
        sawEleven = false;
        for (const DesktopNote &row : noted.desktopNotes)
            if (row.id == note.id && colorToInt(row.color) == 11) sawEleven = true;
        QVERIFY(sawEleven);
    }
}

void StorageV11Tests::migratesV5ToV11()
{
    const QString inboxId = newUuid();
    const QString entityId = newUuid();
    const QString noteId = newUuid();
    const QString deviceId = newUuid();
    const qint64 now = 1770000000000LL;
    QStringList statements = v5SchemaStatements(inboxId, QString::number(now));
    statements.append(QStringLiteral("INSERT INTO entities(id,kind,title,list_id,sort_order,pinned_at_utc_ms,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1','task','v5 置顶任务','%2',5,%3,%4,%4)").arg(entityId, inboxId).arg(now + 2000).arg(now));
    statements.append(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1','%2','%3',5,'10,20,340,360',9,2,1,%4,%4)").arg(noteId, entityId, deviceId).arg(now));
    QVERIFY(seed(dbPath(), statements));

    QString error;
    QVERIFY2(Database::instance().openAt(dbPath(), &error), qPrintable(error));
    QCOMPARE(Database::schemaVersion(), 11);
    QCOMPARE(scalar(QStringLiteral("PRAGMA user_version")).toInt(), 11);
    const QList<QVariantMap> entityColumns = tableInfo(QStringLiteral("entities"));
    QVERIFY(hasColumn(entityColumns, QStringLiteral("pinned_order")));
    QVERIFY(hasColumn(entityColumns, QStringLiteral("all_day_end_date")));
    QVERIFY(hasColumn(entityColumns, QStringLiteral("continuous_reminder")));
    QVERIFY(hasColumn(entityColumns, QStringLiteral("recurrence_cycle")));
    const QList<QVariantMap> listColumns = tableInfo(QStringLiteral("lists"));
    QVERIFY(hasColumn(listColumns, QStringLiteral("icon")));
    QVERIFY(hasColumn(listColumns, QStringLiteral("color")));
    QVERIFY(hasColumn(listColumns, QStringLiteral("archived_at_utc_ms")));
    QVERIFY(hasColumn(listColumns, QStringLiteral("pinned")));
    QVERIFY(hasColumn(tableInfo(QStringLiteral("folders")), QStringLiteral("icon")));
    QVERIFY(hasColumn(tableInfo(QStringLiteral("reminder_deliveries")), QStringLiteral("acknowledged_at_utc_ms")));
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='trigger' AND name LIKE 'prevent_inbox%'")).toInt(), 3);
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_order FROM entities WHERE id='%1'").arg(entityId)).toLongLong(), qint64(0));
    QCOMPARE(scalar(QStringLiteral("SELECT sort_order FROM entities WHERE id='%1'").arg(entityId)).toInt(), 5);
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_at_utc_ms FROM entities WHERE id='%1'").arg(entityId)).toLongLong(), now + 2000);
    QCOMPARE(scalar(QStringLiteral("SELECT color FROM desktop_notes WHERE id='%1'").arg(noteId)).toInt(), 5);
    QCOMPARE(scalar(QStringLiteral("SELECT geometry FROM desktop_notes WHERE id='%1'").arg(noteId)).toString(), QStringLiteral("10,20,340,360"));
    QCOMPARE(scalar(QStringLiteral("SELECT layer FROM desktop_notes WHERE id='%1'").arg(noteId)).toInt(), 2);
    const QString notesSql = scalar(QStringLiteral("SELECT sql FROM sqlite_master WHERE type='table' AND name='desktop_notes'")).toString();
    QVERIFY(notesSql.contains(QStringLiteral("color BETWEEN 0 AND 11")));
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name='idx_desktop_device' AND tbl_name='desktop_notes'")).toInt(), 1);
    {
        QSqlQuery check(Database::instance().connection());
        QVERIFY(check.exec(QStringLiteral("PRAGMA foreign_key_check")));
        QVERIFY(!check.next());
        QVERIFY(check.exec(QStringLiteral("PRAGMA integrity_check")));
        QVERIFY(check.next());
        QCOMPARE(check.value(0).toString(), QStringLiteral("ok"));
    }
    TaskRepository repository(Database::instance().connection());
    EntitySnapshot snapshot;
    QVERIFY2(repository.load(&snapshot, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(snapshot, entityId), qint64(0));
    bool sawNote = false;
    for (const DesktopNote &note : snapshot.desktopNotes) {
        if (note.id != noteId) continue;
        sawNote = true;
        QCOMPARE(colorToInt(note.color), 5);
        QCOMPARE(note.geometry, QRect(10, 20, 340, 360));
        QCOMPARE(note.zOrder, 9);
        QCOMPARE(layerToInt(note.layer), 2);
        QVERIFY(note.open);
    }
    QVERIFY(sawNote);
}

void StorageV11Tests::migratesV9ToV11()
{
    const QString inboxId = newUuid();
    const QString entityId = newUuid();
    const QString noteA = newUuid();
    const QString noteB = newUuid();
    const qint64 now = 1770000000000LL;
    QStringList statements = v9SchemaStatements(inboxId, QString::number(now));
    statements.append(QStringLiteral("INSERT INTO entities(id,kind,title,list_id,sort_order,pinned_at_utc_ms,continuous_reminder,recurrence_cycle,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1','task','v9 置顶任务','%2',8,%3,1,2,%4,%4)").arg(entityId, inboxId).arg(now + 500).arg(now));
    statements.append(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1','%2','%3',0,'0,0,300,220',1,1,1,%4,%4)").arg(noteA, entityId, newUuid()).arg(now));
    statements.append(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1','%2','%3',5,'-20,30,360,300',7,2,0,%4,%4)").arg(noteB, entityId, newUuid()).arg(now));
    QVERIFY(seed(dbPath(), statements));
    const QList<QVariantMap> beforeNotes = inspectRowsAt(dbPath(), QStringLiteral("SELECT * FROM desktop_notes ORDER BY id"));

    QString error;
    QVERIFY2(Database::instance().openAt(dbPath(), &error), qPrintable(error));
    QCOMPARE(scalar(QStringLiteral("PRAGMA user_version")).toInt(), 11);
    QVERIFY(hasColumn(tableInfo(QStringLiteral("entities")), QStringLiteral("pinned_order")));
    QVERIFY(!hasColumn(tableInfo(QStringLiteral("entities")), QStringLiteral("pinned_order_marker")));
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='desktop_notes_v11'")).toInt(), 0);
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_order FROM entities WHERE id='%1'").arg(entityId)).toLongLong(), qint64(0));
    QCOMPARE(scalar(QStringLiteral("SELECT sort_order FROM entities WHERE id='%1'").arg(entityId)).toInt(), 8);
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_at_utc_ms FROM entities WHERE id='%1'").arg(entityId)).toLongLong(), now + 500);
    QCOMPARE(scalar(QStringLiteral("SELECT continuous_reminder FROM entities WHERE id='%1'").arg(entityId)).toInt(), 1);
    QCOMPARE(scalar(QStringLiteral("SELECT recurrence_cycle FROM entities WHERE id='%1'").arg(entityId)).toInt(), 2);
    const QList<QVariantMap> afterNotes = inspectRowsAt(dbPath(), QStringLiteral("SELECT * FROM desktop_notes ORDER BY id"));
    QCOMPARE(afterNotes, beforeNotes);
    const QString notesSql = scalar(QStringLiteral("SELECT sql FROM sqlite_master WHERE type='table' AND name='desktop_notes'")).toString();
    QVERIFY(notesSql.contains(QStringLiteral("color BETWEEN 0 AND 11")));
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name='idx_desktop_device' AND tbl_name='desktop_notes'")).toInt(), 1);
    {
        QSqlQuery check(Database::instance().connection());
        QVERIFY(check.exec(QStringLiteral("PRAGMA foreign_key_check")));
        QVERIFY(!check.next());
    }

    {
        TaskRepository repository(Database::instance().connection());
        EntitySnapshot snapshot;
        QVERIFY2(repository.load(&snapshot, &error), qPrintable(error));
        QCOMPARE(pinnedOrderOf(snapshot, entityId), qint64(0));
        QCOMPARE(snapshot.desktopNotes.size(), 2);

        StoredEntity changed;
        for (const StoredEntity &candidate : snapshot.entities)
            if (candidate.entity.id == entityId) changed = candidate;
        changed.entity.pinnedOrder = 3;
        changed.entity.updatedAt = utcNow();
        EntityChanges changes;
        changes.saves.append(changed);
        EntitySnapshot updated;
        QVERIFY2(repository.apply(&changes, &updated, &error), qPrintable(error));
        QCOMPARE(pinnedOrderOf(updated, entityId), qint64(3));
        QCOMPARE(scalar(QStringLiteral("SELECT pinned_order FROM entities WHERE id='%1'").arg(entityId)).toLongLong(), qint64(3));
    }

    {
        QSqlQuery accepted(Database::instance().connection());
        accepted.prepare(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                        "VALUES(?,?,?,?,?,?,?,?,?,?)"));
        accepted.addBindValue(newUuid()); accepted.addBindValue(entityId); accepted.addBindValue(newUuid());
        accepted.addBindValue(11); accepted.addBindValue(QStringLiteral("")); accepted.addBindValue(0);
        accepted.addBindValue(1); accepted.addBindValue(1); accepted.addBindValue(now); accepted.addBindValue(now);
        QVERIFY2(accepted.exec(), qPrintable(accepted.lastError().text()));
        QSqlQuery rejected(Database::instance().connection());
        rejected.prepare(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                        "VALUES(?,?,?,?,?,?,?,?,?,?)"));
        rejected.addBindValue(newUuid()); rejected.addBindValue(entityId); rejected.addBindValue(newUuid());
        rejected.addBindValue(12); rejected.addBindValue(QStringLiteral("")); rejected.addBindValue(0);
        rejected.addBindValue(1); rejected.addBindValue(0); rejected.addBindValue(now); rejected.addBindValue(now);
        QVERIFY(!rejected.exec());
        QSqlQuery cleanupNotes(Database::instance().connection());
        QVERIFY(cleanupNotes.exec(QStringLiteral("DELETE FROM desktop_notes WHERE color=11")));
    }
    Database::instance().close();
    QVERIFY2(Database::instance().openAt(dbPath(), &error), qPrintable(error));
    QCOMPARE(scalar(QStringLiteral("PRAGMA user_version")).toInt(), 11);
}

void StorageV11Tests::v9MigrationFailureRollsBack()
{
    const QString inboxId = newUuid();
    const QString entityId = newUuid();
    const QString noteId = newUuid();
    const qint64 now = 1770000000000LL;
    QStringList statements = v9SchemaStatements(inboxId, QString::number(now));
    statements.append(QStringLiteral("INSERT INTO entities(id,kind,title,list_id,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1','task','v9 保留','%2',%3,%3)").arg(entityId, inboxId).arg(now));
    statements.append(QStringLiteral("INSERT INTO desktop_notes(id,entity_id,device_id,color,geometry,z_order,layer,open,created_at_utc_ms,updated_at_utc_ms) "
                                     "VALUES('%1','%2','%3',4,'1,2,3,4',2,1,1,%4,%4)").arg(noteId, entityId, newUuid()).arg(now));
    statements.append(QStringLiteral("CREATE TABLE desktop_notes_v11(seed_value TEXT)"));
    statements.append(QStringLiteral("INSERT INTO desktop_notes_v11(seed_value) VALUES('keep')"));
    QVERIFY(seed(dbPath(), statements));

    QString error;
    QVERIFY(!Database::instance().openAt(dbPath(), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("v9→v11")), qPrintable(error));
    QVERIFY(!Database::instance().isOpen());
    QCOMPARE(inspectAt(dbPath(), QStringLiteral("PRAGMA user_version")).toInt(), 9);
    QCOMPARE(inspectAt(dbPath(), QStringLiteral("SELECT COUNT(*) FROM desktop_notes WHERE id='%1'").arg(noteId)).toInt(), 1);
    QCOMPARE(inspectAt(dbPath(), QStringLiteral("SELECT color FROM desktop_notes WHERE id='%1'").arg(noteId)).toInt(), 4);
    QVERIFY(inspectAt(dbPath(), QStringLiteral("SELECT sql FROM sqlite_master WHERE type='table' AND name='desktop_notes'")).toString()
            .contains(QStringLiteral("color BETWEEN 0 AND 5")));
    QCOMPARE(inspectAt(dbPath(), QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name='idx_desktop_device'")).toInt(), 1);
    QCOMPARE(inspectAt(dbPath(), QStringLiteral("SELECT seed_value FROM desktop_notes_v11")).toString(), QStringLiteral("keep"));
    const QList<QVariantMap> entityColumns = inspectRowsAt(dbPath(), QStringLiteral("PRAGMA table_info('entities')"));
    bool hasPinnedOrder = false;
    for (const QVariantMap &row : entityColumns)
        if (row.value(QStringLiteral("name")).toString() == QStringLiteral("pinned_order")) hasPinnedOrder = true;
    QVERIFY(!hasPinnedOrder);
    QCOMPARE(inspectAt(dbPath(), QStringLiteral("SELECT COUNT(*) FROM entities WHERE id='%1'").arg(entityId)).toInt(), 1);

    // 失败后仍可正常打开其他有效库（连接与 PRAGMA 未残留异常）。
    const QString otherPath = QDir(m_directory->path()).filePath(QStringLiteral("other.db"));
    QVERIFY2(Database::instance().openAt(otherPath, &error), qPrintable(error));
    QCOMPARE(scalar(QStringLiteral("PRAGMA user_version")).toInt(), 11);
    QCOMPARE(scalar(QStringLiteral("PRAGMA foreign_keys")).toInt(), 1);
}

void StorageV11Tests::rejectsLegacyV10AndFuture()
{
    const QString legacy = QDir(m_directory->path()).filePath(QStringLiteral("legacy-v10.db"));
    QVERIFY(seed(legacy, {QStringLiteral("CREATE TABLE legacy_data(id TEXT PRIMARY KEY,value TEXT)"),
                          QStringLiteral("INSERT INTO legacy_data VALUES('a','keep')"),
                          QStringLiteral("PRAGMA user_version=10"),
                          QStringLiteral("PRAGMA application_id=%1").arg(Database::applicationId())}));
    QFile legacyFile(legacy);
    QVERIFY(legacyFile.open(QIODevice::ReadOnly));
    const QByteArray legacyBytes = legacyFile.readAll();
    legacyFile.close();
    QString error;
    QVERIFY(!Database::instance().openAt(legacy, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("v10")) || error.contains(QStringLiteral("schema 10")), qPrintable(error));
    QVERIFY(!Database::instance().isOpen());
    QCOMPARE(inspectAt(legacy, QStringLiteral("PRAGMA user_version")).toInt(), 10);
    QCOMPARE(inspectAt(legacy, QStringLiteral("SELECT value FROM legacy_data WHERE id='a'")).toString(), QStringLiteral("keep"));
    QVERIFY(legacyFile.open(QIODevice::ReadOnly));
    QCOMPARE(legacyFile.readAll(), legacyBytes);
    legacyFile.close();
    QVERIFY(!QFile::exists(legacy + QStringLiteral("-wal")));
    QVERIFY(!QFile::exists(legacy + QStringLiteral("-shm")));

    const QString future = QDir(m_directory->path()).filePath(QStringLiteral("future-v12.db"));
    QVERIFY(seed(future, {QStringLiteral("CREATE TABLE future_data(id TEXT PRIMARY KEY,value TEXT)"),
                          QStringLiteral("INSERT INTO future_data VALUES('b','keep')"),
                          QStringLiteral("PRAGMA user_version=12"),
                          QStringLiteral("PRAGMA application_id=%1").arg(Database::applicationId())}));
    error.clear();
    QVERIFY(!Database::instance().openAt(future, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!Database::instance().isOpen());
    QCOMPARE(inspectAt(future, QStringLiteral("PRAGMA user_version")).toInt(), 12);
    QCOMPARE(inspectAt(future, QStringLiteral("SELECT value FROM future_data WHERE id='b'")).toString(), QStringLiteral("keep"));
}

void StorageV11Tests::backupPinnedOrderV6AndOldCompatibility()
{
    QString error;
    QVERIFY2(Database::instance().openAt(dbPath(), &error), qPrintable(error));
    TaskRepository repository(Database::instance().connection());
    EntitySnapshot snapshot;
    QVERIFY2(repository.load(&snapshot, &error), qPrintable(error));
    const QString inboxId = localValue(snapshot, QStringLiteral("inbox_list_id"));

    Entity task;
    task.id = newUuid();
    task.kind = EntityKind::Task;
    task.title = QStringLiteral("备份置顶任务");
    task.listId = inboxId;
    task.timeZone = defaultTimeZone();
    task.createdAt = utcNow();
    task.updatedAt = task.createdAt;
    task.pinnedAt = task.createdAt;
    task.pinnedOrder = 7;
    StoredEntity stored;
    stored.entity = task;
    EntityChanges changes;
    changes.saves.append(stored);
    EntitySnapshot after;
    QVERIFY2(repository.apply(&changes, &after, &error), qPrintable(error));
    const QString id = task.id;

    QJsonObject entityJson = entitycodec::toJson(task);
    QCOMPARE(entityJson.value(QStringLiteral("pinnedOrder")).toInt(), 7);
    Entity decoded;
    QVERIFY2(entitycodec::fromJson(entityJson, &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.pinnedOrder, qint64(7));
    QJsonObject legacyEntityJson = entityJson;
    legacyEntityJson.remove(QStringLiteral("pinnedOrder"));
    Entity legacyDecoded;
    QVERIFY2(entitycodec::fromJson(legacyEntityJson, &legacyDecoded, &error), qPrintable(error));
    QCOMPARE(legacyDecoded.pinnedOrder, qint64(0));
    QJsonObject badEntityJson = entityJson;
    badEntityJson.insert(QStringLiteral("pinnedOrder"), -1);
    Entity rejected;
    QVERIFY(!entitycodec::fromJson(badEntityJson, &rejected, &error));
    Entity negative = task;
    negative.pinnedOrder = -1;
    QVERIFY(!entitycodec::validate(negative, &error));

    EntitySnapshot source;
    QVERIFY2(repository.load(&source, &error), qPrintable(error));
    const QJsonObject root = backupcodec::toJson(source);
    QCOMPARE(root.value(QStringLiteral("format")).toString(), QStringLiteral("KylinMemo.Entities"));
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 6);
    QCOMPARE(entityBackupObject(root, id).value(QStringLiteral("pinnedOrder")).toInt(), 7);

    EntitySnapshot restored;
    QVector<EntityEvent> events;
    QString timezone;
    QVERIFY2(backupcodec::fromJson(root, &restored, &events, &timezone, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(restored, id), qint64(7));
    QCOMPARE(timezone, defaultTimeZone());

    QJsonObject oldRoot = root;
    oldRoot.insert(QStringLiteral("version"), 5);
    QJsonArray oldEntities = oldRoot.value(QStringLiteral("entities")).toArray();
    for (int i = 0; i < oldEntities.size(); ++i) {
        QJsonObject object = oldEntities.at(i).toObject();
        object.remove(QStringLiteral("pinnedOrder"));
        oldEntities.replace(i, object);
    }
    oldRoot.insert(QStringLiteral("entities"), oldEntities);
    EntitySnapshot oldRestored;
    QVERIFY2(backupcodec::fromJson(oldRoot, &oldRestored, &events, &timezone, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(oldRestored, id), qint64(0));

    QJsonObject futureRoot = root;
    futureRoot.insert(QStringLiteral("version"), 7);
    EntitySnapshot futureRestored;
    QVERIFY(!backupcodec::fromJson(futureRoot, &futureRestored, &events, &timezone, &error));

    QJsonObject invalidRoot = root;
    QJsonArray invalidEntities = invalidRoot.value(QStringLiteral("entities")).toArray();
    for (int i = 0; i < invalidEntities.size(); ++i) {
        QJsonObject object = invalidEntities.at(i).toObject();
        if (object.value(QStringLiteral("id")).toString() == id)
            object.insert(QStringLiteral("pinnedOrder"), -1);
        invalidEntities.replace(i, object);
    }
    invalidRoot.insert(QStringLiteral("entities"), invalidEntities);
    EntitySnapshot invalidRestored;
    QVERIFY(!backupcodec::fromJson(invalidRoot, &invalidRestored, &events, &timezone, &error));

    EntitySnapshot imported = restored;
    for (StoredEntity &row : imported.entities)
        if (row.entity.id == id) row.entity.pinnedOrder = 11;
    EntitySnapshot afterImport;
    QVERIFY2(repository.replaceAll(imported, events, timezone, utcNow(), &afterImport, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(afterImport, id), qint64(11));
    QCOMPARE(scalar(QStringLiteral("SELECT pinned_order FROM entities WHERE id='%1'").arg(id)).toLongLong(), qint64(11));
    EntitySnapshot reloaded;
    QVERIFY2(repository.load(&reloaded, &error), qPrintable(error));
    QCOMPARE(pinnedOrderOf(reloaded, id), qint64(11));
}

QTEST_GUILESS_MAIN(StorageV11Tests)
#include "tst_storage_v11.moc"
