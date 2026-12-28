#ifndef KYLINMEMO_ENTITY_H
#define KYLINMEMO_ENTITY_H

#include "../Common.h"
#include "Recurrence.h"

#include <QDate>
#include <QDateTime>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

namespace kl {

enum class EntityKind { Task = 0, Note = 1 };
enum class TaskStatus { Active = 0, Completed = 1, Abandoned = 2 };

inline QString entityKindName(EntityKind kind)
{
    switch (kind) {
    case EntityKind::Task: return QStringLiteral("task");
    case EntityKind::Note: return QStringLiteral("note");
    }
    return QString();
}
inline EntityKind entityKindFromName(const QString &name)
{
    return name == QStringLiteral("note") ? EntityKind::Note : EntityKind::Task;
}

inline QString taskStatusName(TaskStatus status)
{
    switch (status) {
    case TaskStatus::Active: return QStringLiteral("active");
    case TaskStatus::Completed: return QStringLiteral("completed");
    case TaskStatus::Abandoned: return QStringLiteral("abandoned");
    }
    return QString();
}
inline TaskStatus taskStatusFromName(const QString &name)
{
    if (name == QStringLiteral("completed")) return TaskStatus::Completed;
    if (name == QStringLiteral("abandoned")) return TaskStatus::Abandoned;
    return TaskStatus::Active;
}

// 文件夹外观的写入口径与清单一致：name trim 后 1..64；icon 复用清单图标校验
// （空 = 默认文件夹图标，否则 emoji 文本 ≤16 个 UTF-16 码元，拒绝控制字符）。
struct Folder {
    QString id;
    QString name;
    QString icon;
    int sortOrder = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};

// 清单外观与归档的写入口径：
// - name：trim 后 1..64 字符；
// - icon：空字符串表示默认 normal-list 图标，否则是 emoji 文本（≤16 个 UTF-16 码元，足够容纳家庭组合 emoji）；
// - color：空字符串表示无颜色，否则必须为 #RRGGBB；
// - archivedAtUtcMs：0 未归档，>0 归档时刻（收集箱永不可归档）。
enum { kListNameMaxLength = 64, kListIconMaxUtf16Units = 16 };
inline bool isValidListColor(const QString &color)
{
    if (color.isEmpty()) return true;
    if (color.size() != 7 || color.at(0) != QLatin1Char('#')) return false;
    for (int i = 1; i < 7; ++i) {
        const QChar digit = color.at(i);
        const bool hex = (digit >= QLatin1Char('0') && digit <= QLatin1Char('9'))
            || (digit >= QLatin1Char('a') && digit <= QLatin1Char('f'))
            || (digit >= QLatin1Char('A') && digit <= QLatin1Char('F'));
        if (!hex) return false;
    }
    return true;
}
inline bool isValidListIcon(const QString &icon)
{
    if (icon.isEmpty()) return true;
    if (icon.size() > kListIconMaxUtf16Units) return false;
    // 只拒绝控制字符；ZWJ（Cf）是家庭组合 emoji 的组成部分，必须放行。
    for (const QChar unit : icon)
        if (unit.category() == QChar::Other_Control) return false;
    return true;
}

struct TaskList {
    QString id;
    QString folderId;
    EntityKind kind = EntityKind::Task;
    QString name;
    bool inbox = false;
    QString icon;
    QString color;
    qint64 archivedAtUtcMs = 0;
    bool pinned = false;
    int sortOrder = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};
using TaskGroup = TaskList;

struct Section {
    QString id;
    QString listId;
    QString name;
    int sortOrder = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};

struct ChecklistItem {
    QString id;
    QString entityId;
    QString text;
    bool done = false;
    int sortOrder = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};

struct Tag {
    QString id;
    QString name;
    QString normalizedName;
    QString color;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};
struct TaskTag {
    QString id;
    QString entityId;
    QString tagId;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};

struct TaskReminder {
    QString id;
    QString entityId;
    QDateTime triggerAt;
    QDateTime deliveredAt;          // 当前 installation 的瞬态门面；真实值在 reminder_deliveries
    QDateTime acknowledgedAt;       // 当前 installation 的持续提醒确认时刻（仅本地投递行保存）
    int sortOrder = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};

struct ReminderDelivery {
    QString reminderId;
    QString installationId;
    QDateTime scheduledAt;
    QDateTime deliveredAt;
    QDateTime acknowledgedAt;       // 空 = 未确认；持续提醒据此停止
};

struct RecurrenceSeries {
    QString id;
    QString rrule;
    int anchorDay = 0;
    QString timeZone = defaultTimeZone();
    QDateTime dtstartAt;
    QDate dtstartDate;
    QDateTime createdAt;
    QDateTime updatedAt;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};

struct Entity {
    QString id;
    EntityKind kind = EntityKind::Task;
    QString title;
    QString body;
    QString folderId;
    QString listId;
    QString sectionId;
    QString parentId;                // 真正的父子任务关系
    qint64 sortOrder = 0;
    int priority = 0;                // 0 无 / 1 低 / 2 中 / 3 高
    TaskStatus status = TaskStatus::Active;
    bool completed = false;          // UI 门面，始终对应 status == Completed
    bool deleted = false;            // 回收站门面；与业务状态完全分离
    QDateTime pinnedAt;
    // 置顶区内的独立手工顺序：0 = 从未手工排；>0 = 已手工排序（升序，1 在最前）。
    // 置顶排序：pinnedOrder==0 组（pinnedAt 降序，再 id）在前，pinnedOrder>0 组按 pinnedOrder 升序在后；
    // 不复用 sortOrder/pinnedAt。
    qint64 pinnedOrder = 0;
    QDateTime deletedAt;
    QDateTime startAt;               // 绝对时刻，数据库为 UTC ms
    QDateTime dueAt;
    QDate allDayDate;                // 全天仅保存日期，不把午夜伪造成截止时刻
    QDate allDayEndDate;             // 可选的全天结束日期（含）；空 = 单日，必须与 allDayDate 一起出现
    QString timeZone = defaultTimeZone();
    QString recurrenceSeriesId;
    QString occurrenceKey;
    QString rrule;                   // 规范存储（去前缀）：FREQ=... 或 NAME=FORGETTINGCURVE;CYCLE=n
    QString recurrence = QStringLiteral("none"); // UI 门面：none/daily/weekly/monthly/yearly 或规范规则
    int recurrenceCycle = 0;         // 记忆曲线实例周期（0 = 第1天）；不改共享 series
    bool continuousReminder = false; // 任务级持续提醒开关；重复投递窗口为 triggerAt+30 分钟
    QDateTime createdAt;
    QDateTime updatedAt;
    QDateTime completedAt;
    QDateTime abandonedAt;

    QStringList tags;
    QVector<ChecklistItem> checklist;
    QVector<TaskReminder> reminders;

    // 旧单提醒 UI 门面。实际数据保存在 reminders/reminder_deliveries。
    QDateTime reminderAt;
    QDateTime notifiedAt;

    // 旧桌面便签 UI 门面。实际数据保存在当前 device_id 的 desktop_notes 行。
    NoteColor color = NoteColor::Yellow;
    QRect geometry;
    int zOrder = 0;
    NoteLayer layer = NoteLayer::Normal;
};

struct EntityEvent {
    QString id;
    QString entityId;               // 故意不作为数据库外键，永久删除后日志仍存在
    EntityKind entityKind = EntityKind::Task;
    QString entityTitle;
    QString batchId;
    QString type;
    QString field;
    QVariant oldValue;              // null 与空字符串必须区分
    QVariant newValue;
    QDateTime occurredAt;
};

inline int primaryReminderIndex(const Entity &task)
{
    int result = -1;
    // 优先最早的未投递提醒；全部已投递时仍保留最早一条供详情页显示。
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < task.reminders.size(); ++i) {
            const TaskReminder &reminder = task.reminders.at(i);
            if (!reminder.triggerAt.isValid() || (pass == 0 && reminder.deliveredAt.isValid())) continue;
            if (result < 0 || reminder.triggerAt < task.reminders.at(result).triggerAt) result = i;
        }
        if (result >= 0) break;
    }
    return result;
}

struct DesktopNote {
    QString id;
    QString entityId;
    QString deviceId;
    NoteColor color = NoteColor::Yellow;
    QRect geometry;
    int zOrder = 0;
    NoteLayer layer = NoteLayer::Normal;
    bool open = true;
    QDateTime createdAt;
    QDateTime updatedAt;
};

struct ViewDef {
    QString id;
    QString name;
    QString specJson;
    int sortOrder = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
    qint64 revision = 1;
    qint64 serverRevision = 0;
};
struct SyncBinding {
    QString id;
    QString entityType;
    QString entityId;
    QString remoteId;
    QDateTime updatedAt;
};
struct LocalMeta {
    QString key;
    QString value;
};
struct Tombstone {
    QString id;
    QString entityType;
    QString entityId;
    QDateTime deletedAt;
};
struct OutboxItem {
    QString id;
    QString batchId;
    qint64 baseServerRevision = 0;
    QString entityType;
    QString entityId;
    QString operation;
    QString payloadJson = QStringLiteral("{}");
    QDateTime createdAt;
};

inline bool parseRecurrence(const QString &rule, QString *frequency, int *interval)
{
    recurrence::Rule parsed;
    if (!recurrence::parse(rule, &parsed)) return false;
    if (frequency) {
        if (parsed.kind == recurrence::Kind::None) frequency->clear();
        else if (parsed.kind == recurrence::Kind::ForgettingCurve) *frequency = QStringLiteral("ERULE");
        else *frequency = parsed.frequency;
    }
    if (interval) *interval = parsed.interval;
    return true;
}

inline bool isValidRecurrence(const QString &rule)
{
    recurrence::Rule parsed;
    return recurrence::parse(rule, &parsed);
}

inline QString recurrenceRRule(const QString &rule)
{
    recurrence::Rule parsed;
    if (!recurrence::parse(rule, &parsed)) return QString();
    return recurrence::canonical(parsed);
}
inline QString recurrenceName(const QString &rrule)
{
    recurrence::Rule parsed;
    if (!recurrence::parse(rrule, &parsed)) return QStringLiteral("none");
    return recurrence::displayName(parsed);
}

inline QDateTime nextRecurrence(const QDateTime &current, const QString &rule, int anchorDay)
{
    if (!current.isValid()) return QDateTime();
    recurrence::Rule parsed;
    if (!recurrence::parse(rule, &parsed) || parsed.kind == recurrence::Kind::None) return QDateTime();
    QDate nextDate;
    if (!recurrence::nextDate(current.date(), parsed, anchorDay, current.date(), 0, &nextDate))
        return QDateTime();
    QDateTime next = current;
    next.setDate(nextDate);
    return next;
}

inline QDate nextRecurrenceDate(const QDate &current, const QString &rule, int anchorDay)
{
    if (!current.isValid()) return QDate();
    recurrence::Rule parsed;
    if (!recurrence::parse(rule, &parsed) || parsed.kind == recurrence::Kind::None) return QDate();
    QDate next;
    if (!recurrence::nextDate(current, parsed, anchorDay, current, 0, &next)) return QDate();
    return next;
}

} // namespace kl

#endif // KYLINMEMO_ENTITY_H
