#ifndef KYLINMEMO_DATABASE_H
#define KYLINMEMO_DATABASE_H

#include <QSqlDatabase>
#include <QString>

namespace kl {

// 主线程专用 QSQLITE 连接。只接受空库或 KylinMemo application_id + user_version∈{5,6,7,8,9,11}；
// 旧版在打开时于各自单事务内逐级升级到 v11（v5: lists 增加 icon/color/archived_at_utc_ms；
// v5/v6 均再给 folders 增加 icon；v7: entities 增加可空的 all_day_end_date；
// v8: 增加 lists.pinned、entities.continuous_reminder/recurrence_cycle、
// reminder_deliveries.acknowledged_at_utc_ms，并原子重建 recurrence_series 以允许 ERULE；
// v9→v11: entities 增加 pinned_order（0 = 从未手工排），原子重建 desktop_notes 把 color 扩到 0..11）。
// 旧 build/1.0.x 占用的 schema 10 不属于主线，明确拒绝且不改写。
// 失败整体回滚并拒绝打开。
class Database
{
public:
    static Database &instance();
    static int schemaVersion() { return 11; }
    static int applicationId() { return 0x4B4C5354; } // "KLST"

    bool open(QString *error = nullptr);
    bool openAt(const QString &path, QString *error = nullptr);
    void close();
    bool isOpen() const;
    QSqlDatabase connection() const;
    QString path() const { return m_path; }
    QString lastError() const { return m_lastError; }

private:
    Database();
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;
    bool applyPragmas(QString *error);
    bool initializeSchema(QString *error);
    bool migrateFromV5(QString *error);
    bool migrateFromV6(QString *error);
    bool migrateFromV7(QString *error);
    bool migrateFromV8(QString *error);
    bool migrateFromV9(QString *error);
    bool fail(const QString &message, QString *error);

    static const char *kConnectionName;
    QString m_lastError;
    QString m_path;
    bool m_ready = false;
};

} // namespace kl

#endif // KYLINMEMO_DATABASE_H
