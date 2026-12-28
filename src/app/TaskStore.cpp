#include "TaskStore.h"

#include "../domain/AttachmentCodec.h"
#include "../domain/BackupCodec.h"
#include "../domain/EntityCodec.h"
#include "../domain/FilterSpec.h"
#include "../domain/ViewSpec.h"

#include <QFile>
#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QTimeZone>
#include <algorithm>
#include <functional>
#include <utility>

namespace kl {
namespace {

QDateTime plannedAt(const Entity &task) { return task.dueAt.isValid() ? task.dueAt : task.startAt; }
QString occurrenceKey(const Entity &task)
{
    if (task.allDayDate.isValid()) return task.allDayDate.toString(Qt::ISODate);
    const QDateTime plan = plannedAt(task);
    return plan.isValid() ? QString::number(utcMs(plan)) : QString();
}
QDate plannedLocalDate(const Entity &task)
{
    if (task.allDayDate.isValid()) return task.allDayDate;
    const QDateTime plan = plannedAt(task);
    if (!plan.isValid()) return QDate();
    QTimeZone zone(task.timeZone.toUtf8());
    if (!zone.isValid()) zone = QTimeZone(defaultTimeZone().toUtf8());
    return plan.toTimeZone(zone).date();
}
QDate seriesStartDate(const RecurrenceSeries &series, const QString &fallbackZone)
{
    if (series.dtstartDate.isValid()) return series.dtstartDate;
    if (series.dtstartAt.isValid()) {
        QTimeZone zone(series.timeZone.toUtf8());
        if (!zone.isValid()) zone = QTimeZone(fallbackZone.toUtf8());
        if (!zone.isValid()) zone = QTimeZone(defaultTimeZone().toUtf8());
        return series.dtstartAt.toTimeZone(zone).date();
    }
    return QDate();
}
QSet<TaskStore *> &activeStores()
{
    static QSet<TaskStore *> stores;
    return stores;
}
bool sameChecklist(const ChecklistItem &a, const ChecklistItem &b)
{
    return a.text == b.text && a.done == b.done && a.sortOrder == b.sortOrder;
}
bool sameReminder(const TaskReminder &a, const TaskReminder &b)
{
    return a.triggerAt == b.triggerAt && a.sortOrder == b.sortOrder;
}
TaskTag makeTaskTag(const QString &entityId, const QString &tagId)
{
    TaskTag link; link.id = newUuid(); link.entityId = entityId; link.tagId = tagId; return link;
}
// 清单显示顺序：置顶优先（归档区语义不变，归档清单不因 pinned 改变顺序），
// 再沿用原 sortOrder，最后用 id 稳定回退。
bool listActivePinned(const TaskList &row)
{
    return row.pinned && row.archivedAtUtcMs == 0 && !row.inbox;
}
bool listDisplayLess(const TaskList &a, const TaskList &b)
{
    const bool ap = listActivePinned(a), bp = listActivePinned(b);
    if (ap != bp) return ap;
    if (a.sortOrder != b.sortOrder) return a.sortOrder < b.sortOrder;
    return a.id < b.id;
}
// 顶层“平铺清单 + 文件夹”混合序列的稳定顺序：置顶普通清单优先，随后 sortOrder 优先；
// 同序号时平铺清单在文件夹前（旧 UI 把文件夹排在全部平铺清单之后），再按 id。
// 旧全 0 数据因此退化为“平铺清单在前、文件夹在后、各自 (sortOrder,id)”，与历史 UI 展示一致。
struct TopLevelRow {
    const TaskList *list = nullptr;
    const Folder *folder = nullptr;
    int sortOrder() const { return list ? list->sortOrder : folder->sortOrder; }
    bool isFolder() const { return folder != nullptr; }
    bool isPinned() const { return list && listActivePinned(*list); }
    QString id() const { return list ? list->id : folder->id; }
};
bool topLevelLess(const TopLevelRow &a, const TopLevelRow &b)
{
    if (a.isPinned() != b.isPinned()) return a.isPinned();
    if (a.sortOrder() != b.sortOrder()) return a.sortOrder() < b.sortOrder();
    if (a.isFolder() != b.isFolder()) return !a.isFolder();   // 同序号：清单在文件夹前
    return a.id() < b.id();
}
void addEvent(EntityChanges *changes, const Entity &entity, const QString &type, const QString &field,
              const QVariant &oldValue, const QVariant &newValue, const QDateTime &occurredAt)
{
    EntityEvent event; event.entityId = entity.id; event.entityKind = entity.kind; event.entityTitle = entity.title;
    event.type = type; event.field = field; event.oldValue = oldValue; event.newValue = newValue;
    event.occurredAt = occurredAt; changes->eventSaves.append(event);
}
QVariant msValue(const QDateTime &date)
{
    return date.isValid() ? QVariant(QString::number(utcMs(date))) : QVariant();
}
QVariant idValue(const QString &id)
{
    return id.isEmpty() ? QVariant() : QVariant(id);
}
QString createdSnapshot(const Entity &entity)
{
    QJsonObject root; root.insert(QStringLiteral("title"), entity.title); root.insert(QStringLiteral("body"), entity.body);
    QJsonArray checklist;
    for (const ChecklistItem &item : entity.checklist) {
        QJsonObject row; row.insert(QStringLiteral("id"), item.id); row.insert(QStringLiteral("text"), item.text);
        row.insert(QStringLiteral("done"), item.done); checklist.append(row);
    }
    root.insert(QStringLiteral("checklist"), checklist);
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}
QString tagSnapshot(const QStringList &tags)
{
    QStringList normalized;
    for (const QString &tag : tags) if (!tag.trimmed().isEmpty()) normalized.append(tag.trimmed());
    std::sort(normalized.begin(), normalized.end(), [](const QString &a, const QString &b) {
        const int result = QString::compare(a, b, Qt::CaseInsensitive); return result != 0 ? result < 0 : a < b;
    });
    QJsonArray array; for (const QString &tag : normalized) array.append(tag);
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}
bool validFilterName(const QString &name)
{
    return !name.isEmpty() && name.size() <= 64 && !name.contains(QChar::Null)
        && !name.contains(QLatin1Char('\n')) && !name.contains(QLatin1Char('\r'));
}
class RestoreFiles
{
public:
    RestoreFiles(const QString &dataDir, const QString &attachmentRoot)
        : m_root(attachmentRoot), m_workspace(QDir(dataDir).filePath(QStringLiteral(".restore-%1").arg(newUuid()))),
          m_staging(QDir(m_workspace).filePath(QStringLiteral("staging"))),
          m_backup(QDir(m_workspace).filePath(QStringLiteral("backup"))) {}
    QString stagingPath(const Attachment &attachment) const { return QDir(m_staging).filePath(attachment.relativePath); }
    bool create(QString *error)
    {
        if (m_root.isEmpty() || !QDir().mkpath(m_staging) || !QDir().mkpath(m_backup))
            return fail(error, QStringLiteral("无法创建独立附件暂存目录"));
        return true;
    }
    bool swap(QString *error)
    {
        if (!QDir().mkpath(m_root)) return rollbackWithError(error, QStringLiteral("无法创建附件根目录"));
        const QFileInfoList oldFiles = QDir(m_root).entryInfoList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks);
        for (const QFileInfo &file : oldFiles) {
            const QString source = file.absoluteFilePath(), backup = QDir(m_backup).filePath(file.fileName());
            if (!move(source, backup)) return rollbackWithError(error, QStringLiteral("无法备份本机旧附件: ") + file.fileName());
        }
        const QFileInfoList stagedFiles = QDir(m_staging).entryInfoList(QDir::Files | QDir::NoSymLinks);
        for (const QFileInfo &file : stagedFiles) {
            const QString source = file.absoluteFilePath(), target = QDir(m_root).filePath(file.fileName());
            if (!move(source, target)) return rollbackWithError(error, QStringLiteral("无法将暂存附件移动到最终路径: ") + file.fileName());
        }
        return true;
    }
    bool rollback(QString *error)
    {
        bool ok = true; QString firstError;
        for (int i = m_moves.size() - 1; i >= 0; --i) {
            const Move &move = m_moves.at(i);
            if (!QFile::rename(move.second, move.first)) {
                ok = false;
                if (firstError.isEmpty()) firstError = move.second;
            }
        }
        if (!ok) return fail(error, QStringLiteral("附件交换回滚失败，恢复目录已保留: ") + firstError);
        m_moves.clear();
        if (!removeWorkspace()) return fail(error, QStringLiteral("附件已回滚，但暂存目录清理失败: ") + m_workspace);
        return true;
    }
    bool cleanup(QString *error)
    {
        m_moves.clear();
        if (!removeWorkspace()) return fail(error, QStringLiteral("导入已提交，但旧附件备份清理失败: ") + m_workspace);
        return true;
    }
private:
    using Move = QPair<QString, QString>;
    bool removeWorkspace()
    {
        // Qt 5.12/Windows 对只含空子目录的根目录 removeRecursively 不稳定，分别清理并核实结果。
        QDir staging(m_staging), backup(m_backup), workspace(m_workspace);
        staging.removeRecursively(); backup.removeRecursively(); workspace.removeRecursively();
        return !QDir(m_staging).exists() && !QDir(m_backup).exists() && !QDir(m_workspace).exists();
    }
    static bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
    bool move(const QString &source, const QString &target)
    {
        if (!QFile::rename(source, target)) return false;
        m_moves.append(qMakePair(source, target)); return true;
    }
    bool rollbackWithError(QString *error, const QString &message)
    {
        QString rollbackError; rollback(&rollbackError);
        return fail(error, rollbackError.isEmpty() ? message : message + QStringLiteral("；") + rollbackError);
    }
    QString m_root, m_workspace, m_staging, m_backup;
    QVector<Move> m_moves;
};
}

TaskStore::TaskStore(const QSqlDatabase &database, QObject *parent) : QObject(parent), m_repository(database)
{
    activeStores().insert(this);
}
TaskStore::~TaskStore()
{
    activeStores().remove(this);
}

bool TaskStore::fail(const QString &message, QString *error)
{
    m_lastError = message;
    if (error) *error = message;
    emit errorOccurred(message);
    return false;
}
bool TaskStore::ensureLoaded() { return m_loaded ? true : fail(QStringLiteral("请先加载任务数据")); }

bool TaskStore::load(QString *error)
{
    if (!m_attachmentStore) m_attachmentStore.reset(new AttachmentStore(dataDirPath()));
    EntitySnapshot snapshot; QString failure;
    if (!m_repository.load(&snapshot, &failure)) return fail(failure, error);
    m_snapshot = snapshot; m_loaded = true; ++m_snapshotVersion; m_lastError.clear();
    if (error) error->clear();
    emit groupsChanged(); emit tasksReset(); return true;
}

QVector<Entity> TaskStore::entities() const
{
    QVector<Entity> result; result.reserve(m_snapshot.entities.size());
    for (const StoredEntity &stored : m_snapshot.entities) {
        Entity value = stored.entity; applyDesktopFacade(&value); result.append(value);
    }
    return result;
}
QHash<QString, qint64> TaskStore::entityRevisions() const
{
    QHash<QString, qint64> revisions;
    revisions.reserve(m_snapshot.entities.size());
    for (const StoredEntity &row : m_snapshot.entities)
        revisions.insert(row.entity.id, row.revision);
    return revisions;
}
QVector<TaskGroup> TaskStore::groups() const
{
    QVector<TaskGroup> result;
    QVector<TaskList> sorted = m_snapshot.lists;
    std::sort(sorted.begin(), sorted.end(), listDisplayLess);
    for (const TaskList &row : sorted) if (!row.inbox) result.append(row);
    return result;
}
QVector<TaskList> TaskStore::lists() const
{
    QVector<TaskList> result = m_snapshot.lists;
    std::sort(result.begin(), result.end(), listDisplayLess);
    return result;
}
QVector<Folder> TaskStore::folders() const { return m_snapshot.folders; }
QVector<Section> TaskStore::sections() const { return m_snapshot.sections; }
const StoredEntity *TaskStore::find(const QString &id) const
{
    for (const StoredEntity &stored : m_snapshot.entities) if (stored.entity.id == id) return &stored;
    return nullptr;
}
const TaskList *TaskStore::findList(const QString &id) const
{
    for (const TaskList &row : m_snapshot.lists) if (row.id == id) return &row;
    return nullptr;
}
const RecurrenceLink *TaskStore::linkFor(const QString &sourceId) const
{
    for (const RecurrenceLink &link : m_snapshot.recurrenceLinks) if (link.sourceId == sourceId) return &link;
    return nullptr;
}
const Attachment *TaskStore::findAttachment(const QString &id) const
{
    for (const Attachment &row : m_snapshot.attachments) if (row.id == id && find(row.entityId)) return &row;
    return nullptr;
}
const TaskReminder *TaskStore::findReminder(const QString &id) const
{
    for (const TaskReminder &row : m_snapshot.reminders) if (row.id == id && find(row.entityId)) return &row;
    return nullptr;
}
const ChecklistItem *TaskStore::findChecklistItem(const QString &id) const
{
    for (const ChecklistItem &row : m_snapshot.checklistItems) if (row.id == id && find(row.entityId)) return &row;
    return nullptr;
}
bool TaskStore::hasGroup(const QString &id) const
{
    if (id.isEmpty()) return true;
    for (const TaskList &row : m_snapshot.lists) if (row.id == id) return true;
    return false;
}
bool TaskStore::hasFolder(const QString &id) const
{
    if (id.isEmpty()) return true;
    for (const Folder &row : m_snapshot.folders) if (row.id == id) return true;
    return false;
}
bool TaskStore::hasSection(const QString &id) const
{
    if (id.isEmpty()) return true;
    for (const Section &row : m_snapshot.sections) if (row.id == id) return true;
    return false;
}
Entity TaskStore::entity(const QString &id) const
{
    const StoredEntity *stored = find(id); if (!stored) return Entity(); Entity value = stored->entity; applyDesktopFacade(&value); return value;
}

QVector<Attachment> TaskStore::attachments(const QString &entityId) const
{
    QVector<Attachment> result; if (!find(entityId)) return result;
    for (const Attachment &row : m_snapshot.attachments) if (row.entityId == entityId) result.append(row);
    return result;
}
QString TaskStore::attachmentFilePath(const Attachment &attachment) const
{
    if (!m_attachmentStore) return QString();
    const Attachment *known = findAttachment(attachment.id);
    if (!known || known->relativePath != attachment.relativePath) return QString();
    const QString path = m_attachmentStore->filePath(attachment);
    return !path.isEmpty() && QFile::exists(path) && QFileInfo(path).isFile() ? path : QString();
}
int TaskStore::nextAttachmentSortOrder(const QString &entityId) const
{
    int order = 0;
    for (const Attachment &row : m_snapshot.attachments) if (row.entityId == entityId) order = qMax(order, row.sortOrder + 1);
    return order;
}
QVector<TaskReminder> TaskStore::reminders(const QString &entityId) const { return entity(entityId).reminders; }

QString TaskStore::installationId() const { return localMeta(QStringLiteral("installation_id")); }
QString TaskStore::deviceId() const { return localMeta(QStringLiteral("device_id")); }
QString TaskStore::inboxListId() const { return localMeta(QStringLiteral("inbox_list_id")); }
QString TaskStore::localMeta(const QString &key) const
{
    for (const LocalMeta &row : m_snapshot.localMeta) if (row.key == key) return row.value;
    return QString();
}

bool TaskStore::commit(EntityChanges *changes, bool reset)
{
    EntitySnapshot snapshot; QString failure; QSet<QString> changedIds, desktopChangedIds;
    for (const DesktopNote &note : changes->desktopNoteSaves) { changedIds.insert(note.entityId); desktopChangedIds.insert(note.entityId); }
    for (const QString &id : changes->desktopNoteRemovals) {
        for (const DesktopNote &note : m_snapshot.desktopNotes) if (note.id == id) {
            changedIds.insert(note.entityId); desktopChangedIds.insert(note.entityId);
        }
    }
    for (const StoredEntity &row : changes->removals) changedIds.insert(row.entity.id);
    for (const StoredEntity &row : changes->touches) changedIds.insert(row.entity.id);
    for (const StoredEntity &row : changes->saves) changedIds.insert(row.entity.id);
    for (const ChecklistItem &row : changes->checklistSaves) changedIds.insert(row.entityId);
    for (const TaskReminder &row : changes->reminderSaves) changedIds.insert(row.entityId);
    for (const ReminderDelivery &row : changes->deliverySaves) {
        const TaskReminder *reminder = findReminder(row.reminderId); if (reminder) changedIds.insert(reminder->entityId);
    }
    for (const ReminderDeliveryRepeat &row : changes->deliveryRepeats) {
        const TaskReminder *reminder = findReminder(row.reminderId); if (reminder) changedIds.insert(reminder->entityId);
    }
    for (const ReminderDeliveryAck &row : changes->deliveryAcks) {
        const TaskReminder *reminder = findReminder(row.reminderId); if (reminder) changedIds.insert(reminder->entityId);
    }
    for (const QString &id : changes->checklistRemovals) {
        const ChecklistItem *item = findChecklistItem(id); if (item) changedIds.insert(item->entityId);
    }
    for (const QString &id : changes->reminderRemovals) {
        const TaskReminder *reminder = findReminder(id); if (reminder) changedIds.insert(reminder->entityId);
    }
    QSet<QString> removedTasks;
    for (const StoredEntity &row : changes->removals) removedTasks.insert(row.entity.id);
    // 同一批里完整保存的实体不再重复 touch；多个孩子变更也只 touch 父级一次。
    // 否则先推进父级 revision，随后按旧 revision 保存父级会让正常拖放 CAS 失败。
    QSet<QString> savedIds, touchedIds;
    for (const StoredEntity &row : changes->saves) savedIds.insert(row.entity.id);
    for (int index = changes->touches.size() - 1; index >= 0; --index) {
        const QString id = changes->touches.at(index).entity.id;
        if (savedIds.contains(id) || touchedIds.contains(id)) changes->touches.remove(index);
        else touchedIds.insert(id);
    }
    // 父任务永久删除会级联真正子任务，文件清理必须覆盖整个子树。
    bool grew = true;
    while (grew) {
        grew = false;
        for (const StoredEntity &row : m_snapshot.entities)
            if (!removedTasks.contains(row.entity.id) && removedTasks.contains(row.entity.parentId)) {
                removedTasks.insert(row.entity.id); changedIds.insert(row.entity.id); grew = true;
            }
    }
    QStringList cleanupPaths;
    for (const Attachment &row : m_snapshot.attachments)
        if (removedTasks.contains(row.entityId)) cleanupPaths.append(row.relativePath);
    for (const Attachment &row : changes->attachmentRemovals) cleanupPaths.append(row.relativePath);
    for (const QString &id : changes->groupRemovals)
        for (const StoredEntity &row : m_snapshot.entities) if (row.entity.listId == id) changedIds.insert(row.entity.id);
    for (const QString &id : changes->sectionRemovals)
        for (const StoredEntity &row : m_snapshot.entities) if (row.entity.sectionId == id) changedIds.insert(row.entity.id);
    if (!m_repository.apply(changes, &snapshot, &failure)) return fail(failure);
    m_snapshot = snapshot; ++m_snapshotVersion; m_lastError.clear();
    const bool groupChanges = !changes->groupSaves.isEmpty() || !changes->groupRemovals.isEmpty()
        || !changes->folderSaves.isEmpty() || !changes->folderRemovals.isEmpty()
        || !changes->sectionSaves.isEmpty() || !changes->sectionRemovals.isEmpty()
        || !changes->viewDefSaves.isEmpty() || !changes->viewDefRemovals.isEmpty();
    if (groupChanges) emit groupsChanged();
    for (const QString &id : changedIds) emit taskChanged(id);
    for (const QString &id : desktopChangedIds) emit desktopNoteChanged(id);
    for (const Attachment &row : changes->attachmentSaves) emit attachmentsChanged(row.entityId);
    for (const Attachment &row : changes->attachmentRemovals) emit attachmentsChanged(row.entityId);
    for (const QString &id : removedTasks) emit attachmentsChanged(id);
    if (reset || !changes->removals.isEmpty() || !changes->generationSourceId.isEmpty() || groupChanges) emit tasksReset();
    if (m_attachmentStore) {
        QStringList orphans;
        for (const QString &path : cleanupPaths) { QString ignored; if (!m_attachmentStore->removeFile(path, &ignored)) orphans.append(path); }
        if (!orphans.isEmpty()) emit errorOccurred(QStringLiteral("附件清理失败，已保留孤儿文件: ") + orphans.join(QStringLiteral(", ")));
    }
    return true;
}

bool TaskStore::prepareSave(Entity value, EntityChanges *changes)
{
    const StoredEntity *previous = value.id.isEmpty() ? nullptr : find(value.id);
    if (!value.id.isEmpty() && !previous) return fail(QStringLiteral("任务不存在"));
    const bool inserting = !previous;
    const QDateTime now = utcNow(); QString failure;
    if (inserting) {
        value.id = newUuid();
        if (value.status == TaskStatus::Active && value.completed) value.status = TaskStatus::Completed;
        value.completed = value.status == TaskStatus::Completed;
    } else {
        if (value.kind != previous->entity.kind) return fail(QStringLiteral("实体类型转换必须使用 convertKind"));
        const bool completedChanged = value.completed != previous->entity.completed;
        const bool statusChanged = value.status != previous->entity.status;
        if (completedChanged && !statusChanged) value.status = value.completed ? TaskStatus::Completed : TaskStatus::Active;
        value.completed = value.status == TaskStatus::Completed;
    }
    if (value.listId.isEmpty()) value.listId = inboxListId();
    if (!hasFolder(value.folderId) || !hasGroup(value.listId) || !hasSection(value.sectionId)) return fail(QStringLiteral("文件夹/清单/section 不存在"));
    if (!value.sectionId.isEmpty()) {
        for (const Section &section : m_snapshot.sections) if (section.id == value.sectionId && section.listId != value.listId)
            return fail(QStringLiteral("section 必须属于任务所在清单"));
    }
    const StoredEntity *parent = value.parentId.isEmpty() ? nullptr : find(value.parentId);
    if (!value.parentId.isEmpty() && (!parent || value.parentId == value.id))
        return fail(QStringLiteral("父任务不存在或形成循环"));
    if (parent && !previous) changes->touches.append(*parent);
    if (previous && value.parentId != previous->entity.parentId) {
        if (!previous->entity.parentId.isEmpty()) {
            const StoredEntity *oldParent = find(previous->entity.parentId);
            if (!oldParent) return fail(QStringLiteral("原父任务不存在"));
            changes->touches.append(*oldParent);
        }
        if (parent) changes->touches.append(*parent);
    }
    if (previous && previous->entity.deleted && value.status != previous->entity.status) return fail(QStringLiteral("请先恢复回收站任务再改变状态"));
    if (inserting) value.createdAt = now; else value.createdAt = previous->entity.createdAt;
    value.updatedAt = now;
    value.completedAt = value.completed ? (previous && previous->entity.completed ? previous->entity.completedAt : now) : QDateTime();
    value.abandonedAt = value.status == TaskStatus::Abandoned
        ? (previous && previous->entity.status == TaskStatus::Abandoned ? previous->entity.abandonedAt : now) : QDateTime();
    if (value.deleted != value.deletedAt.isValid()) {
        if (previous && value.deleted == previous->entity.deleted) value.deleted = value.deletedAt.isValid();
        else value.deletedAt = value.deleted ? now : QDateTime();
    }
    if (value.deleted && !value.deletedAt.isValid()) value.deletedAt = now;
    if (!value.deleted) value.deletedAt = QDateTime();

    // 置顶手排号独立：未置顶恒为 0；置顶时刻变化（新置顶/重排置顶时间/取消置顶）回到未手排 0。
    if (!value.pinnedAt.isValid() || (previous && value.pinnedAt != previous->entity.pinnedAt))
        value.pinnedOrder = 0;

    QString rule;
    if (previous) {
        if (value.rrule != previous->entity.rrule) rule = value.rrule;
        else if (value.recurrence != previous->entity.recurrence) rule = value.recurrence;
        else rule = previous->entity.rrule;
    } else rule = value.rrule.isEmpty() ? value.recurrence : value.rrule;
    if (rule.isEmpty() || rule == QStringLiteral("none")) rule.clear();
    recurrence::Rule parsedRule;
    QString canonical;
    if (!rule.isEmpty()) {
        if (!recurrence::parse(rule, &parsedRule, &failure)
            || parsedRule.kind == recurrence::Kind::None)
            return fail(QStringLiteral("重复规则非法或包含未支持的扩展"));
        canonical = recurrence::canonical(parsedRule);
        if (canonical.isEmpty()) return fail(QStringLiteral("重复规则非法或包含未支持的扩展"));
    }
    int anchor = 0;
    if (!canonical.isEmpty()) {
        const QDate anchorDate = plannedLocalDate(value);
        if (!anchorDate.isValid()) return fail(QStringLiteral("重复任务必须有计划时间或全天日期"));
        if (parsedRule.kind == recurrence::Kind::Rrule
            && (parsedRule.frequency == QStringLiteral("MONTHLY")
                || parsedRule.frequency == QStringLiteral("YEARLY")))
            anchor = anchorDate.day();
        bool reuse = previous && !previous->entity.recurrenceSeriesId.isEmpty()
            && previous->entity.rrule == canonical;
        const RecurrenceSeries *existingSeries = nullptr;
        int cycle = 0;
        if (reuse) {
            value.recurrenceSeriesId = previous->entity.recurrenceSeriesId;
            for (const RecurrenceSeries &series : m_snapshot.recurrenceSeries)
                if (series.id == value.recurrenceSeriesId) {
                    existingSeries = &series;
                    if (series.anchorDay > 0) anchor = series.anchorDay;
                }
            if (parsedRule.kind == recurrence::Kind::ForgettingCurve)
                cycle = previous->entity.recurrenceCycle;
        } else {
            value.recurrenceSeriesId = newUuid();
            cycle = parsedRule.kind == recurrence::Kind::ForgettingCurve ? parsedRule.cycle : 0;
        }
        value.recurrenceCycle = cycle;
        if (recurrence::usesCalendar(parsedRule)
            && !recurrence::validateDateCoverage(parsedRule, anchorDate, &failure))
            return fail(failure);
        if (previous && previous->entity.recurrenceSeriesId == value.recurrenceSeriesId
            && plannedAt(previous->entity) == plannedAt(value) && previous->entity.allDayDate == value.allDayDate)
            value.occurrenceKey = previous->entity.occurrenceKey;
        else value.occurrenceKey = occurrenceKey(value);
        value.rrule = canonical; value.recurrence = recurrenceName(canonical);
        // 已有 series 的原始开始日期、anchorDay 与记忆曲线起点保持不可变；
        // 编辑单个实例的日期/正文只改该实例，不污染共享 recurrence_series。
        if (!reuse || !existingSeries) {
            RecurrenceSeries series; series.id = value.recurrenceSeriesId; series.rrule = canonical; series.anchorDay = anchor;
            series.timeZone = value.timeZone; series.dtstartAt = plannedAt(value); series.dtstartDate = value.allDayDate;
            series.createdAt = now; series.updatedAt = now;
            changes->seriesSaves.append(series);
        }
    } else {
        value.recurrenceSeriesId.clear(); value.occurrenceKey.clear(); value.rrule.clear();
        value.recurrence = QStringLiteral("none"); value.recurrenceCycle = 0;
    }

    // 单提醒 UI 只编辑最早触发的一条；其他提醒保持不变。
    QString previousPrimaryId;
    if (previous) {
        const int primary = primaryReminderIndex(previous->entity);
        if (primary >= 0) previousPrimaryId = previous->entity.reminders.at(primary).id;
    }
    if (previous && value.reminderAt != previous->entity.reminderAt) {
        int editIndex = -1;
        for (int i = 0; i < value.reminders.size(); ++i) if (value.reminders.at(i).id == previousPrimaryId) editIndex = i;
        if (editIndex < 0) editIndex = primaryReminderIndex(value);
        if (!value.reminderAt.isValid()) {
            if (editIndex >= 0) value.reminders.remove(editIndex);
        } else if (editIndex < 0) {
            TaskReminder reminder; reminder.triggerAt = value.reminderAt; value.reminders.append(reminder);
        } else value.reminders[editIndex].triggerAt = value.reminderAt;
    } else if (inserting && value.reminderAt.isValid() && value.reminders.isEmpty()) {
        TaskReminder reminder; reminder.triggerAt = value.reminderAt; value.reminders.append(reminder);
    }
    QHash<QString, TaskReminder> oldReminders;
    if (previous) for (const TaskReminder &row : previous->entity.reminders) oldReminders.insert(row.id, row);
    QSet<QString> reminderIds;
    for (int i = 0; i < value.reminders.size(); ++i) {
        TaskReminder &row = value.reminders[i];
        if (row.id.isEmpty()) row.id = newUuid();
        if (!isUuid(row.id) || reminderIds.contains(row.id) || (!row.entityId.isEmpty() && row.entityId != value.id)
            || (findReminder(row.id) && !oldReminders.contains(row.id))) return fail(QStringLiteral("提醒 id 非法或不属于当前任务"));
        reminderIds.insert(row.id); row.entityId = value.id; row.sortOrder = i;
        if (!row.triggerAt.isValid()) return fail(QStringLiteral("提醒时间不能为空"));
        if (oldReminders.contains(row.id)) {
            row.createdAt = oldReminders.value(row.id).createdAt;
            const bool sameTrigger = row.triggerAt == oldReminders.value(row.id).triggerAt;
            row.deliveredAt = sameTrigger ? oldReminders.value(row.id).deliveredAt : QDateTime();
            row.acknowledgedAt = sameTrigger ? oldReminders.value(row.id).acknowledgedAt : QDateTime();
            if (!sameReminder(row, oldReminders.value(row.id))) { row.updatedAt = now; changes->reminderSaves.append(row); }
        } else {
            row.deliveredAt = QDateTime(); row.createdAt = now; row.updatedAt = now; changes->reminderSaves.append(row);
        }
    }
    if (previous) for (const TaskReminder &row : previous->entity.reminders)
        if (!reminderIds.contains(row.id)) changes->reminderRemovals.append(row.id);
    const int primary = primaryReminderIndex(value);
    value.reminderAt = primary >= 0 ? value.reminders.at(primary).triggerAt : QDateTime();
    value.notifiedAt = primary >= 0 ? value.reminders.at(primary).deliveredAt : QDateTime();

    QHash<QString, ChecklistItem> oldItems;
    if (previous) for (const ChecklistItem &row : previous->entity.checklist) oldItems.insert(row.id, row);
    QSet<QString> itemIds;
    for (int i = 0; i < value.checklist.size(); ++i) {
        ChecklistItem &row = value.checklist[i];
        if (row.id.isEmpty()) row.id = newUuid();
        if (!isUuid(row.id) || itemIds.contains(row.id) || (!row.entityId.isEmpty() && row.entityId != value.id)
            || (findChecklistItem(row.id) && !oldItems.contains(row.id))) return fail(QStringLiteral("清单项 id 非法或不属于当前任务"));
        itemIds.insert(row.id); row.entityId = value.id; row.sortOrder = i;
        if (oldItems.contains(row.id)) {
            row.createdAt = oldItems.value(row.id).createdAt;
            if (!sameChecklist(row, oldItems.value(row.id))) { row.updatedAt = now; changes->checklistSaves.append(row); }
        } else { row.createdAt = now; row.updatedAt = now; changes->checklistSaves.append(row); }
    }
    if (previous) for (const ChecklistItem &row : previous->entity.checklist)
        if (!itemIds.contains(row.id)) changes->checklistRemovals.append(row.id);

    QSet<QString> wantedTags, existingTags;
    for (const QString &name : value.tags) if (!name.trimmed().isEmpty()) wantedTags.insert(name.trimmed().toLower());
    if (previous) for (const QString &name : previous->entity.tags) existingTags.insert(name.trimmed().toLower());
    if (wantedTags != existingTags) {
        if (previous) for (const TaskTag &link : m_snapshot.taskTags) if (link.entityId == value.id) changes->taskTagRemovals.append(link);
        QHash<QString, Tag> known;
        for (const Tag &tag : m_snapshot.tags) known.insert(tag.normalizedName, tag);
        for (const QString &name : value.tags) {
            const QString trimmed = name.trimmed(), normalized = trimmed.toLower();
            if (normalized.isEmpty()) continue;
            Tag tag = known.value(normalized);
            if (tag.id.isEmpty()) { tag.id = newUuid(); tag.name = trimmed; tag.normalizedName = normalized; changes->tagSaves.append(tag); known.insert(normalized, tag); }
            bool duplicate = false;
            for (const TaskTag &link : changes->taskTagSaves) if (link.entityId == value.id && link.tagId == tag.id) duplicate = true;
            if (!duplicate) changes->taskTagSaves.append(makeTaskTag(value.id, tag.id));
        }
    }

    StoredEntity stored = previous ? *previous : StoredEntity(); stored.entity = value; stored.revision = previous ? previous->revision : 0;
    stored.recurrenceAnchorDay = anchor; changes->saves.append(stored);

    // 桌面外观可随实体保存；open 只由桌面动作修改。
    DesktopNote current = desktopNote(value.id);
    const bool desktopChanged = current.id.isEmpty()
        ? (value.color != NoteColor::Yellow || value.geometry != QRect() || value.zOrder != 0 || value.layer != NoteLayer::Normal)
        : (value.color != current.color || value.geometry != current.geometry
           || value.zOrder != current.zOrder || value.layer != current.layer);
    if (desktopChanged) {
        const bool creatingDesktop = current.id.isEmpty();
        if (creatingDesktop) {
            current.id = newUuid(); current.entityId = value.id; current.deviceId = deviceId(); current.createdAt = now; current.open = false;
        }
        current.color = value.color; current.geometry = value.geometry; current.zOrder = value.zOrder; current.layer = value.layer;
        current.updatedAt = now; changes->desktopNoteSaves.append(current);
    }

    if (!entitycodec::validate(value, &failure)) return fail(failure);
    const bool wasCompleted = previous && previous->entity.completed;
    if (wasCompleted && !value.completed) {
        const RecurrenceLink *link = linkFor(value.id);
        if (link) {
            const StoredEntity *next = find(link->nextId);
            if (!next || next->revision != link->nextRevision || next->entity.status != TaskStatus::Active
                || next->entity.deleted || linkFor(next->entity.id))
                return fail(QStringLiteral("下一重复实例已修改、完成、放弃或删除，不能安全撤销"));
            bool hasAttachments = false, hasChildren = false;
            for (const Attachment &attachment : m_snapshot.attachments)
                if (attachment.entityId == next->entity.id) { hasAttachments = true; break; }
            for (const StoredEntity &candidate : m_snapshot.entities)
                if (candidate.entity.parentId == next->entity.id) { hasChildren = true; break; }
            // 附件导入和子任务创建不一定改变 next.entity.revision，必须单独保护关联数据。
            if (hasAttachments || hasChildren)
                return fail(QStringLiteral("下一重复实例已有附件或子任务，不能安全撤销"));
            changes->removeLinks.append(value.id); changes->removals.append(*next);
        }
    } else if (!wasCompleted && value.completed && !canonical.isEmpty()) {
        if (inserting) return fail(QStringLiteral("请先创建重复任务，再标记完成"));
        if (!linkFor(value.id)) {
            Entity next = value; next.id = newUuid(); next.status = TaskStatus::Active; next.completed = false;
            next.completedAt = QDateTime(); next.abandonedAt = QDateTime(); next.deleted = false; next.deletedAt = QDateTime();
            next.createdAt = now; next.updatedAt = now; next.notifiedAt = QDateTime(); next.parentId.clear();
            QDateTime nextPlan;
            QDate nextOccurrenceDate;
            QDate seriesStart;
            int seriesAnchor = anchor;
            if (!value.recurrenceSeriesId.isEmpty()) {
                for (const RecurrenceSeries &series : m_snapshot.recurrenceSeries)
                    if (series.id == value.recurrenceSeriesId) {
                        if (series.anchorDay > 0) seriesAnchor = series.anchorDay;
                        seriesStart = seriesStartDate(series, value.timeZone);
                    }
            }
            if (value.allDayDate.isValid()) {
                if (!seriesStart.isValid()) seriesStart = value.allDayDate;
                if (!recurrence::nextDate(value.allDayDate, parsedRule, seriesAnchor, seriesStart,
                                          value.recurrenceCycle, &nextOccurrenceDate, &failure))
                    return fail(failure.isEmpty() ? QStringLiteral("下一重复日期超出范围") : failure);
                next.allDayDate = nextOccurrenceDate;
                if (!next.allDayDate.isValid()) return fail(QStringLiteral("下一重复日期超出范围"));
                // 全天范围随开始日期整体平移并保持天数；结束日期越过有效范围同样视为超出。
                next.allDayEndDate = QDate();
                if (value.allDayEndDate.isValid()) {
                    next.allDayEndDate = next.allDayDate.addDays(value.allDayDate.daysTo(value.allDayEndDate));
                    if (!entitycodec::validAllDayDate(next.allDayEndDate)) return fail(QStringLiteral("下一重复日期超出范围"));
                }
                next.startAt = QDateTime(); next.dueAt = QDateTime();
            } else {
                const QDateTime plan = plannedAt(value);
                if (!plan.isValid()) return fail(QStringLiteral("下一重复日期超出范围"));
                QTimeZone zone(value.timeZone.toUtf8());
                if (!zone.isValid()) zone = QTimeZone(defaultTimeZone().toUtf8());
                const QDateTime local = plan.toTimeZone(zone);
                if (!seriesStart.isValid()) seriesStart = local.date();
                if (!recurrence::nextDate(local.date(), parsedRule, seriesAnchor, seriesStart,
                                          value.recurrenceCycle, &nextOccurrenceDate, &failure))
                    return fail(failure.isEmpty() ? QStringLiteral("下一重复日期超出范围") : failure);
                QDateTime nextLocal = local;
                nextLocal.setDate(nextOccurrenceDate);
                nextPlan = nextLocal.toUTC();
                if (!nextPlan.isValid() || !entitycodec::validDate(nextPlan)) return fail(QStringLiteral("下一重复日期超出范围"));
                if (value.dueAt.isValid()) {
                    next.dueAt = nextPlan;
                    if (value.startAt.isValid()) next.startAt = nextPlan.addMSecs(-value.startAt.msecsTo(value.dueAt));
                } else next.startAt = nextPlan;
            }
            next.recurrenceCycle = parsedRule.kind == recurrence::Kind::ForgettingCurve
                ? value.recurrenceCycle + 1 : 0;
            if (next.recurrenceCycle < 0 || next.recurrenceCycle > 999999999)
                return fail(QStringLiteral("重复周期超出范围"));
            next.occurrenceKey = occurrenceKey(next);
            for (TaskReminder &reminder : next.reminders) {
                if (value.allDayDate.isValid()) {
                    const qint64 days = value.allDayDate.daysTo(next.allDayDate);
                    reminder.triggerAt = reminder.triggerAt.toTimeZone(QTimeZone(value.timeZone.toUtf8())).addDays(days).toUTC();
                } else {
                    const qint64 offset = plannedAt(value).msecsTo(reminder.triggerAt);
                    reminder.triggerAt = nextPlan.addMSecs(offset);
                }
                if (!reminder.triggerAt.isValid() || !entitycodec::validDate(reminder.triggerAt)) return fail(QStringLiteral("下一提醒时间超出范围"));
                reminder.id = newUuid(); reminder.entityId = next.id; reminder.deliveredAt = QDateTime();
                reminder.acknowledgedAt = QDateTime();
                reminder.createdAt = now; reminder.updatedAt = now; changes->reminderSaves.append(reminder);
            }
            const int nextPrimary = primaryReminderIndex(next);
            next.reminderAt = nextPrimary >= 0 ? next.reminders.at(nextPrimary).triggerAt : QDateTime();
            for (ChecklistItem &item : next.checklist) {
                item.id = newUuid(); item.entityId = next.id; item.done = false; item.createdAt = now; item.updatedAt = now;
                changes->checklistSaves.append(item);
            }
            StoredEntity generated; generated.entity = next; generated.revision = 0; generated.recurrenceAnchorDay = anchor;
            changes->generatedTaskIndex = changes->saves.size(); changes->generationSourceId = value.id; changes->saves.append(generated);
            RecurrenceLink link; link.id = newUuid();             link.sourceId = value.id; link.nextId = next.id; link.nextRevision = 1; changes->recurrenceLinkSaves.append(link);
            const QVector<TaskTag> sourceTagLinks = changes->taskTagSaves;
            for (const TaskTag &link : sourceTagLinks)
                if (link.entityId == value.id) changes->taskTagSaves.append(makeTaskTag(next.id, link.tagId));
            if (wantedTags == existingTags) for (const TaskTag &link : m_snapshot.taskTags)
                if (link.entityId == value.id) changes->taskTagSaves.append(makeTaskTag(next.id, link.tagId));
            // 新 occurrence 的桌面投影不自动复制；附件也保留在原实例。
        }
    }
    recordSaveEvents(previous, value, changes, now);
    if (changes->generatedTaskIndex >= 0 && changes->generatedTaskIndex < changes->saves.size()) {
        const Entity &generated = changes->saves.at(changes->generatedTaskIndex).entity;
        addEvent(changes, generated, QStringLiteral("created"), QString(), QVariant(), createdSnapshot(generated), now);
    }
    return true;
}

void TaskStore::recordSaveEvents(const StoredEntity *previous, const Entity &value, EntityChanges *changes, const QDateTime &now)
{
    if (!previous) {
        addEvent(changes, value, QStringLiteral("created"), QString(), QVariant(), createdSnapshot(value), now);
        return;
    }
    const Entity &old = previous->entity;
    const auto scalar = [&](const QString &field, const QVariant &before, const QVariant &after) {
        if (before != after) addEvent(changes, value, QStringLiteral("changed"), field, before, after, now);
    };
    if (old.deleted != value.deleted) {
        addEvent(changes, value, value.deleted ? QStringLiteral("trashed") : QStringLiteral("restored"),
                 QStringLiteral("deleted"), old.deleted ? QStringLiteral("1") : QStringLiteral("0"),
                 value.deleted ? QStringLiteral("1") : QStringLiteral("0"), now);
    }
    scalar(QStringLiteral("status"), taskStatusName(old.status), taskStatusName(value.status));
    scalar(QStringLiteral("due"), msValue(old.dueAt), msValue(value.dueAt));
    scalar(QStringLiteral("start"), msValue(old.startAt), msValue(value.startAt));
    scalar(QStringLiteral("allDayDate"), old.allDayDate.isValid() ? QVariant(old.allDayDate.toString(Qt::ISODate)) : QVariant(),
           value.allDayDate.isValid() ? QVariant(value.allDayDate.toString(Qt::ISODate)) : QVariant());
    scalar(QStringLiteral("allDayEndDate"), old.allDayEndDate.isValid() ? QVariant(old.allDayEndDate.toString(Qt::ISODate)) : QVariant(),
           value.allDayEndDate.isValid() ? QVariant(value.allDayEndDate.toString(Qt::ISODate)) : QVariant());
    scalar(QStringLiteral("priority"), QString::number(old.priority), QString::number(value.priority));
    scalar(QStringLiteral("list"), idValue(old.listId), idValue(value.listId));
    scalar(QStringLiteral("section"), idValue(old.sectionId), idValue(value.sectionId));
    scalar(QStringLiteral("pinned"), msValue(old.pinnedAt), msValue(value.pinnedAt));
    scalar(QStringLiteral("recurrence"), old.rrule.isEmpty() ? QStringLiteral("none") : old.rrule,
           value.rrule.isEmpty() ? QStringLiteral("none") : value.rrule);
    scalar(QStringLiteral("recurrenceCycle"), QString::number(old.recurrenceCycle),
           QString::number(value.recurrenceCycle));
    scalar(QStringLiteral("continuousReminder"), old.continuousReminder ? QStringLiteral("1") : QStringLiteral("0"),
           value.continuousReminder ? QStringLiteral("1") : QStringLiteral("0"));
    scalar(QStringLiteral("folder"), idValue(old.folderId), idValue(value.folderId));
    scalar(QStringLiteral("parent"), idValue(old.parentId), idValue(value.parentId));
    scalar(QStringLiteral("timeZone"), old.timeZone, value.timeZone);
    scalar(QStringLiteral("sortOrder"), QString::number(old.sortOrder), QString::number(value.sortOrder));
    scalar(QStringLiteral("pinnedOrder"), QString::number(old.pinnedOrder), QString::number(value.pinnedOrder));
    const auto normalizedTags = [](const QStringList &tags) {
        QStringList result; for (const QString &tag : tags) if (!tag.trimmed().isEmpty()) result.append(tag.trimmed().toLower());
        result.sort(); return result;
    };
    if (normalizedTags(old.tags) != normalizedTags(value.tags)) scalar(QStringLiteral("tags"), tagSnapshot(old.tags), tagSnapshot(value.tags));

    QHash<QString, TaskReminder> oldReminders;
    for (const TaskReminder &row : old.reminders) oldReminders.insert(row.id, row);
    QSet<QString> currentReminderIds;
    for (const TaskReminder &row : value.reminders) {
        currentReminderIds.insert(row.id);
        const auto before = oldReminders.constFind(row.id);
        if (before == oldReminders.constEnd())
            addEvent(changes, value, QStringLiteral("reminder_added"), QStringLiteral("reminder"), QVariant(), row.id, now);
        else if (before->triggerAt != row.triggerAt)
            addEvent(changes, value, QStringLiteral("changed"), QStringLiteral("reminder.%1").arg(row.id),
                     msValue(before->triggerAt), msValue(row.triggerAt), now);
    }
    for (const TaskReminder &row : old.reminders) if (!currentReminderIds.contains(row.id))
        addEvent(changes, value, QStringLiteral("reminder_removed"), QStringLiteral("reminder"), row.id, QVariant(), now);

    QHash<QString, ChecklistItem> oldItems;
    for (const ChecklistItem &row : old.checklist) oldItems.insert(row.id, row);
    for (const ChecklistItem &row : value.checklist) {
        const auto before = oldItems.constFind(row.id);
        if (before != oldItems.constEnd() && before->done != row.done)
            addEvent(changes, value, QStringLiteral("changed"), QStringLiteral("checklist.%1.done").arg(row.id),
                     before->done ? QStringLiteral("1") : QStringLiteral("0"), row.done ? QStringLiteral("1") : QStringLiteral("0"), now);
    }
    if (!m_journal.hasActiveSessionForEntity(value.id))
        changes->eventSaves.append(m_journal.eventsForDirectSave(old, value, now));
}

QString TaskStore::createTask(const QString &title, const QString &listId, const QString &sectionId,
                              const QString &parentId, const QDate &allDayDate, const QDateTime &startAt,
                              const QDateTime &dueAt, const QDateTime &reminderAt, const QString &recurrence,
                              const QDate &allDayEndDate, const QVector<QDateTime> &reminders,
                              bool continuousReminder)
{
    if (!ensureLoaded()) return QString();
    Entity value; value.kind = EntityKind::Task; value.title = title;
    value.allDayDate = allDayDate; value.allDayEndDate = allDayEndDate;
    value.startAt = startAt; value.dueAt = dueAt;
    value.reminderAt = reminderAt; value.recurrence = recurrence;
    value.continuousReminder = continuousReminder;
    value.listId = listId; value.sectionId = sectionId; value.parentId = parentId;
    // 空 id 交给 prepareSave 统一分配 UUID/sortOrder 并入同一次提交；无效时刻在那里整单拒绝。
    for (const QDateTime &triggerAt : reminders) { TaskReminder row; row.triggerAt = triggerAt.toUTC(); value.reminders.append(row); }
    EntityChanges changes;
    if (!prepareSave(value, &changes)) return QString();
    if (!commit(&changes, true)) return QString();
    return changes.saves.first().entity.id;
}
QString TaskStore::createSubtask(const QString &title, const QString &parentId)
{
    if (!ensureLoaded()) return QString();
    // 父项必须从当前快照重读：存在、未删除、active 的任务；笔记/完成/放弃/回收站一律拒绝。
    const StoredEntity *parentStored = parentId.isEmpty() ? nullptr : find(parentId);
    if (!parentStored) { fail(QStringLiteral("父任务不存在")); return QString(); }
    const Entity &parent = parentStored->entity;
    if (parent.kind != EntityKind::Task || parent.status != TaskStatus::Active || parent.deleted) {
        fail(QStringLiteral("父任务必须是未删除的进行中任务"));
        return QString();
    }
    Entity value;
    value.kind = EntityKind::Task;
    value.title = title;
    value.listId = parent.listId; value.sectionId = parent.sectionId; value.parentId = parent.id;
    // 只继承日期语义：时间视图（今天/明天/最近7天/已过期）按 effectiveDate 聚合，
    // 复制 allDayDate/allDayEndDate/startAt/dueAt/timeZone 让子任务与父项同桶立即可见。
    value.allDayDate = parent.allDayDate; value.allDayEndDate = parent.allDayEndDate;
    value.startAt = parent.startAt; value.dueAt = parent.dueAt;
    value.timeZone = parent.timeZone;
    // 不继承置顶、提醒、重复/完成状态：pinnedAt/reminders/rrule 保持新任务默认空值。
    qint64 order = 0;
    for (const StoredEntity &row : m_snapshot.entities)
        if (row.entity.parentId == parent.id) order = qMax(order, row.entity.sortOrder + 1);
    value.sortOrder = order;                                    // 同级末尾 max+1
    EntityChanges changes;
    if (!prepareSave(value, &changes)) return QString();        // 父子校验由 prepareSave 复用
    if (!commit(&changes, true)) return QString();
    return changes.saves.first().entity.id;
}
QString TaskStore::createNote(const QString &title, const QString &listId, const QString &sectionId)
{
    if (!ensureLoaded()) return QString();
    Entity value; value.kind = EntityKind::Note; value.title = title; value.listId = listId; value.sectionId = sectionId;
    EntityChanges changes;
    if (!prepareSave(value, &changes)) return QString();
    if (!commit(&changes, true)) return QString();
    return changes.saves.first().entity.id;
}
bool TaskStore::saveTask(Entity value)
{
    if (!ensureLoaded()) return false;
    EntityChanges changes; const bool inserting = value.id.isEmpty();
    return prepareSave(value, &changes) && commit(&changes, inserting);
}
bool TaskStore::convertKind(const QString &id, EntityKind kind)
{
    if (!ensureLoaded()) return false;
    if (!find(id)) return fail(QStringLiteral("实体不存在"));
    EntitySnapshot after; QString failure;
    if (!m_repository.convertKind(id, kind, &after, &failure)) return fail(failure);
    m_snapshot = after; ++m_snapshotVersion; m_lastError.clear();
    emit taskChanged(id); emit tasksReset();
    return true;
}
QString TaskStore::cloneTask(const QString &id)
{
    if (!ensureLoaded()) return QString();
    const StoredEntity *source = find(id);
    if (!source) { fail(QStringLiteral("任务不存在")); return QString(); }
    Entity value = source->entity;
    value.id.clear(); value.parentId.clear();
    value.status = TaskStatus::Active; value.completed = false; value.deleted = false;
    value.createdAt = QDateTime(); value.updatedAt = QDateTime(); value.completedAt = QDateTime();
    value.abandonedAt = QDateTime(); value.deletedAt = QDateTime();
    value.recurrenceSeriesId.clear(); value.occurrenceKey.clear(); value.rrule.clear(); value.recurrence = QStringLiteral("none");
    value.recurrenceCycle = 0; value.continuousReminder = false;
    value.pinnedOrder = 0;
    value.reminders.clear(); value.reminderAt = QDateTime(); value.notifiedAt = QDateTime();
    value.color = NoteColor::Yellow; value.geometry = QRect(); value.zOrder = 0; value.layer = NoteLayer::Normal;
    for (ChecklistItem &item : value.checklist) {
        item.id.clear(); item.entityId.clear(); item.createdAt = QDateTime(); item.updatedAt = QDateTime();
    }
    EntityChanges changes;
    if (!prepareSave(value, &changes) || !commit(&changes, true)) return QString();
    return changes.saves.first().entity.id;
}
bool TaskStore::setCompleted(const QString &id, bool completed)
{
    if (!ensureLoaded()) return false; Entity value = entity(id);
    if (value.id.isEmpty()) return fail(QStringLiteral("任务不存在"));
    if (value.completed == completed) { m_lastError.clear(); return true; }
    value.completed = completed; return saveTask(value);
}
bool TaskStore::setStatus(const QString &id, TaskStatus status)
{
    if (!ensureLoaded()) return false; Entity value = entity(id);
    if (value.id.isEmpty()) return fail(QStringLiteral("任务不存在"));
    if (value.status == status) { m_lastError.clear(); return true; } value.status = status; return saveTask(value);
}
bool TaskStore::abandonTask(const QString &id) { return setStatus(id, TaskStatus::Abandoned); }
bool TaskStore::setPinnedAt(const QString &id, const QDateTime &pinnedAt)
{
    if (!ensureLoaded()) return false;
    const StoredEntity *stored = find(id);
    if (!stored) return fail(QStringLiteral("实体不存在"));
    const QDateTime normalized = pinnedAt.isValid() ? pinnedAt.toUTC() : QDateTime();
    if (!entitycodec::validDate(normalized)) return fail(QStringLiteral("置顶时间超出有效范围"));
    if (stored->entity.pinnedAt == normalized) { m_lastError.clear(); return true; }
    StoredEntity updated = *stored; updated.entity.pinnedAt = normalized; updated.entity.pinnedOrder = 0; updated.entity.updatedAt = utcNow();
    EntityChanges changes; changes.saves.append(updated);
    addEvent(&changes, updated.entity, QStringLiteral("changed"), QStringLiteral("pinned"),
             msValue(stored->entity.pinnedAt), msValue(normalized), updated.entity.updatedAt);
    return commit(&changes);
}
bool TaskStore::trashTask(const QString &id)
{
    if (!ensureLoaded()) return false; Entity value = entity(id);
    if (value.id.isEmpty()) return fail(QStringLiteral("任务不存在"));
    if (value.deleted) return true; value.deleted = true; return saveTask(value);
}
bool TaskStore::restoreTask(const QString &id)
{
    if (!ensureLoaded()) return false; Entity value = entity(id);
    if (value.id.isEmpty()) return fail(QStringLiteral("任务不存在"));
    if (!value.deleted) return true; value.deleted = false; return saveTask(value);
}
bool TaskStore::deletePermanently(const QString &id)
{
    if (!ensureLoaded()) return false; const StoredEntity *stored = find(id);
    if (!stored) return fail(QStringLiteral("任务不存在"));
    if (!stored->entity.deleted) return fail(QStringLiteral("请先把任务移到回收站"));
    EntityChanges changes; changes.removals.append(*stored);
    QSet<QString> deletedIds; deletedIds.insert(id);
    bool grew = true;
    while (grew) {
        grew = false;
        for (const StoredEntity &candidate : m_snapshot.entities)
            if (!deletedIds.contains(candidate.entity.id) && deletedIds.contains(candidate.entity.parentId)) {
                deletedIds.insert(candidate.entity.id); grew = true;
            }
    }
    const QDateTime now = utcNow();
    for (const StoredEntity &candidate : m_snapshot.entities) if (deletedIds.contains(candidate.entity.id))
        addEvent(&changes, candidate.entity, QStringLiteral("deleted"), QString(), candidate.entity.id, QVariant(), now);
    if (!stored->entity.parentId.isEmpty()) {
        const StoredEntity *parent = find(stored->entity.parentId);
        if (parent) changes.touches.append(*parent);
    }
    return commit(&changes, true);
}

int TaskStore::nextListSortOrder(const QString &folderId) const
{
    int order = 0;
    for (const TaskList &row : m_snapshot.lists) {
        if (row.folderId != folderId) continue;
        order = qMax(order, row.sortOrder + 1);
    }
    // 顶层清单与文件夹共用排序序列：新建落到两者最大值之后，UI 合并展示不会插进文件夹中间。
    if (folderId.isEmpty())
        for (const Folder &row : m_snapshot.folders) order = qMax(order, row.sortOrder + 1);
    return order;
}
int TaskStore::nextFolderSortOrder() const
{
    int order = 0;
    for (const Folder &row : m_snapshot.folders) order = qMax(order, row.sortOrder + 1);
    for (const TaskList &row : m_snapshot.lists) if (row.folderId.isEmpty()) order = qMax(order, row.sortOrder + 1);
    return order;
}

QString TaskStore::createFolder(const QString &name, const QString &icon)
{
    if (!ensureLoaded()) return QString();
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kListNameMaxLength)
        { fail(QStringLiteral("文件夹名称必须为 1..%1 个字符").arg(kListNameMaxLength)); return QString(); }
    if (!isValidListIcon(icon)) { fail(QStringLiteral("文件夹图标超出长度限制")); return QString(); }
    const QDateTime now = utcNow(); Folder row; row.id = newUuid(); row.name = trimmed; row.icon = icon;
    row.sortOrder = nextFolderSortOrder(); row.createdAt = now; row.updatedAt = now;
    EntityChanges changes; changes.folderSaves.append(row); return commit(&changes) ? row.id : QString();
}
bool TaskStore::renameFolder(const QString &id, const QString &name)
{
    if (!ensureLoaded()) return false;
    if (id.isEmpty() || !hasFolder(id)) return fail(QStringLiteral("文件夹不存在"));
    for (const Folder &row : m_snapshot.folders) if (row.id == id) {
        Folder updated = row;
        updated.name = name; updated.updatedAt = utcNow();
        return saveFolder(updated);
    } return fail(QStringLiteral("文件夹不存在"));
}
bool TaskStore::saveFolder(const Folder &folder)
{
    if (!ensureLoaded()) return false;
    const Folder *existing = nullptr;
    for (const Folder &row : m_snapshot.folders) if (row.id == folder.id) existing = &row;
    if (folder.id.isEmpty() || !existing) return fail(QStringLiteral("文件夹不存在"));
    // 旧草稿必须基于本 store 的当前快照；repository 还会核对实际数据库 revision。
    if (folder.revision != existing->revision)
        return fail(QStringLiteral("文件夹已被其他操作修改，请重新加载"));
    Folder row = *existing;
    row.name = folder.name.trimmed();
    if (row.name == existing->name.trimmed()) row.name = existing->name; // 原名更新保留旧库原文
    row.icon = folder.icon;
    row.sortOrder = folder.sortOrder;
    if (row.name.isEmpty()) return fail(QStringLiteral("文件夹名称不能为空"));
    // 长度上限只约束新建与真正改名；旧库历史长名称的原名更新照常放行。
    if (row.name != existing->name && row.name.size() > kListNameMaxLength)
        return fail(QStringLiteral("文件夹名称必须为 1..%1 个字符").arg(kListNameMaxLength));
    if (!isValidListIcon(row.icon)) return fail(QStringLiteral("文件夹图标超出长度限制"));
    if (row.sortOrder < 0) return fail(QStringLiteral("文件夹排序非法"));
    if (row.name == existing->name && row.icon == existing->icon && row.sortOrder == existing->sortOrder) {
        m_lastError.clear(); return true;
    }
    row.updatedAt = utcNow();
    EntityChanges changes; changes.folderSaves.append(row); return commit(&changes);
}
bool TaskStore::moveList(const QString &sourceId, const QString &targetFolderId,
                         const QString &targetListId, bool after)
{
    if (!ensureLoaded()) return false;
    // source/target 都从当前快照重读；陈旧引用直接拒绝，不落任何写入。
    const TaskList *source = findList(sourceId);
    if (sourceId.isEmpty() || !source) return fail(QStringLiteral("清单不存在"));
    if (source->inbox) return fail(QStringLiteral("系统 inbox 不可移动"));
    if (source->archivedAtUtcMs > 0) return fail(QStringLiteral("已归档清单不可移动"));
    if (!targetFolderId.isEmpty() && !hasFolder(targetFolderId)) return fail(QStringLiteral("目标文件夹不存在"));
    if (!targetListId.isEmpty()) {
        const TaskList *anchor = findList(targetListId);
        if (!anchor) return fail(QStringLiteral("目标清单不存在"));
        if (anchor->inbox) return fail(QStringLiteral("不能以系统 inbox 作为移动目标"));
        if (anchor->archivedAtUtcMs > 0) return fail(QStringLiteral("不能以已归档清单作为移动目标"));
        if (anchor->folderId != targetFolderId) return fail(QStringLiteral("目标清单不在目标文件夹内"));
        if (anchor->id == source->id) return fail(QStringLiteral("不能相对自身移动清单"));
    }
    const QString sourceFolderId = source->folderId;
    const QDateTime now = utcNow();
    EntityChanges changes;
    bool changed = false;
    // 混合序列按目标位置整体写入：每行（清单或文件夹）只出现一次，避免同批 CAS 重复保存。
    const auto saveTopLevel = [&now, &changes, &changed](const QVector<TopLevelRow> &rows) {
        for (int i = 0; i < rows.size(); ++i) {
            const TopLevelRow &row = rows.at(i);
            if (row.list) {
                if (row.list->folderId.isEmpty() && row.list->sortOrder == i) continue;
                TaskList value = *row.list;
                value.folderId.clear(); value.sortOrder = i; value.updatedAt = now;
                changes.groupSaves.append(value); changed = true;
            } else {
                if (row.folder->sortOrder == i) continue;
                Folder value = *row.folder;
                value.sortOrder = i; value.updatedAt = now;
                changes.folderSaves.append(value); changed = true;
            }
        }
    };
    if (targetFolderId.isEmpty()) {
        // 顶层是“平铺清单 + 文件夹”混合序列：去掉 source 后按锚点位置（或末尾）重插，整体规范为 0..n-1。
        QVector<TopLevelRow> merged;
        for (const TaskList &row : m_snapshot.lists)
            if (row.folderId.isEmpty() && row.id != sourceId) merged.append(TopLevelRow{&row, nullptr});
        for (const Folder &row : m_snapshot.folders) merged.append(TopLevelRow{nullptr, &row});
        std::sort(merged.begin(), merged.end(), topLevelLess);
        int insertAt = merged.size();                       // 目标空 = 混合序列末尾
        if (!targetListId.isEmpty())
            for (int i = 0; i < merged.size(); ++i)
                if (merged.at(i).list && merged.at(i).list->id == targetListId) insertAt = after ? i + 1 : i;
        merged.insert(insertAt, TopLevelRow{source, nullptr});
        saveTopLevel(merged);
    } else {
        // 文件夹容器是纯清单序列：排序后重插 source 并规范为 0..n-1。
        QVector<TaskList> destination;
        for (const TaskList &row : m_snapshot.lists) if (row.folderId == targetFolderId && row.id != sourceId) destination.append(row);
        std::sort(destination.begin(), destination.end(), listDisplayLess);
        int insertAt = destination.size();                   // 目标空 = 容器末尾
        if (!targetListId.isEmpty())
            for (int i = 0; i < destination.size(); ++i) if (destination.at(i).id == targetListId) insertAt = after ? i + 1 : i;
        destination.insert(insertAt, *source);
        for (int i = 0; i < destination.size(); ++i) {
            const TaskList &row = destination.at(i);
            if (row.folderId == targetFolderId && row.sortOrder == i) continue;   // 位置未变就不写
            TaskList value = row;
            value.folderId = targetFolderId; value.sortOrder = i; value.updatedAt = now;
            changes.groupSaves.append(value); changed = true;
        }
    }
    // 跨容器移动后源容器同样规范化：顶层规范化混合序列（不含 source），文件夹规范化剩余清单。
    if (sourceFolderId != targetFolderId) {
        if (sourceFolderId.isEmpty()) {
            QVector<TopLevelRow> merged;
            for (const TaskList &row : m_snapshot.lists)
                if (row.folderId.isEmpty() && row.id != sourceId) merged.append(TopLevelRow{&row, nullptr});
            for (const Folder &row : m_snapshot.folders) merged.append(TopLevelRow{nullptr, &row});
            std::sort(merged.begin(), merged.end(), topLevelLess);
            saveTopLevel(merged);
        } else {
            QVector<TaskList> remaining;
            for (const TaskList &row : m_snapshot.lists) if (row.folderId == sourceFolderId && row.id != sourceId) remaining.append(row);
            std::sort(remaining.begin(), remaining.end(), listDisplayLess);
            for (int i = 0; i < remaining.size(); ++i) {
                if (remaining.at(i).sortOrder == i) continue;
                TaskList row = remaining.at(i);
                row.sortOrder = i; row.updatedAt = now;
                changes.groupSaves.append(row); changed = true;
            }
        }
    }
    if (!changed) { m_lastError.clear(); return true; }
    return commit(&changes);
}
QString TaskStore::createFolderFromLists(const QString &name, const QString &icon,
                                         const QString &sourceId, const QString &targetId)
{
    if (!ensureLoaded()) return QString();
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kListNameMaxLength)
        { fail(QStringLiteral("文件夹名称必须为 1..%1 个字符").arg(kListNameMaxLength)); return QString(); }
    if (!isValidListIcon(icon)) { fail(QStringLiteral("文件夹图标超出长度限制")); return QString(); }
    const TaskList *source = findList(sourceId);
    const TaskList *target = findList(targetId);
    if (sourceId.isEmpty() || !source) { fail(QStringLiteral("源清单不存在")); return QString(); }
    if (source->inbox) { fail(QStringLiteral("系统 inbox 不可移动")); return QString(); }
    if (source->archivedAtUtcMs > 0) { fail(QStringLiteral("已归档清单不可移动")); return QString(); }
    if (targetId.isEmpty() || !target) { fail(QStringLiteral("目标清单不存在")); return QString(); }
    if (target->inbox) { fail(QStringLiteral("目标必须是普通清单")); return QString(); }
    if (target->archivedAtUtcMs > 0) { fail(QStringLiteral("目标必须是未归档清单")); return QString(); }
    if (!target->folderId.isEmpty()) { fail(QStringLiteral("目标必须是平铺清单")); return QString(); }
    if (source->id == target->id) { fail(QStringLiteral("源清单与目标清单不能相同")); return QString(); }
    const QString sourceFolderId = source->folderId;
    const QDateTime now = utcNow();
    Folder folder;
    folder.id = newUuid(); folder.name = trimmed; folder.icon = icon;
    folder.createdAt = now; folder.updatedAt = now;         // sortOrder 由混合序列分配
    // 顶层混合序列（平铺清单 + 文件夹）在同一事务内整体规范化：
    // 新文件夹精确占据 target 原来的 UI 位置；source 在顶层且位于 target 之前时先移除，位置前移一格。
    QVector<TopLevelRow> full;
    for (const TaskList &row : m_snapshot.lists)
        if (row.folderId.isEmpty()) full.append(TopLevelRow{&row, nullptr});
    for (const Folder &row : m_snapshot.folders) full.append(TopLevelRow{nullptr, &row});
    std::sort(full.begin(), full.end(), topLevelLess);
    int targetIndex = -1, sourceIndex = -1;
    for (int i = 0; i < full.size(); ++i) {
        if (full.at(i).list && full.at(i).list->id == targetId) targetIndex = i;
        if (sourceFolderId.isEmpty() && full.at(i).list && full.at(i).list->id == sourceId) sourceIndex = i;
    }
    const int folderIndex = targetIndex - (sourceIndex >= 0 && sourceIndex < targetIndex ? 1 : 0);
    QVector<TopLevelRow> merged;
    for (int i = 0; i < full.size(); ++i) {
        if (i == targetIndex || i == sourceIndex) continue;
        merged.append(full.at(i));
    }
    merged.insert(folderIndex, TopLevelRow{nullptr, &folder});
    EntityChanges changes;
    for (int i = 0; i < merged.size(); ++i) {
        const TopLevelRow &row = merged.at(i);
        if (row.list) {
            if (row.list->sortOrder == i) continue;          // 顶层清单 folderId 已空，位置未变就不写
            TaskList value = *row.list;
            value.sortOrder = i; value.updatedAt = now;
            changes.groupSaves.append(value);
        } else if (row.folder->id == folder.id) {
            folder.sortOrder = i;                            // 新文件夹占位，循环外一次入队
        } else if (row.folder->sortOrder != i) {
            Folder value = *row.folder;
            value.sortOrder = i; value.updatedAt = now;
            changes.folderSaves.append(value);
        }
    }
    changes.folderSaves.append(folder);                      // 新文件夹一次 INSERT，不重复保存
    // 两清单进入新文件夹，保持原相对顺序（混合序列比较器口径）。
    TaskList first = topLevelLess(TopLevelRow{source, nullptr}, TopLevelRow{target, nullptr}) ? *source : *target;
    TaskList second = first.id == source->id ? *target : *source;
    first.folderId = folder.id; first.sortOrder = 0; first.updatedAt = now;
    second.folderId = folder.id; second.sortOrder = 1; second.updatedAt = now;
    changes.groupSaves.append(first); changes.groupSaves.append(second);
    // source 原来在文件夹里时，剩余清单规范化。
    if (!sourceFolderId.isEmpty()) {
        QVector<TaskList> remaining;
        for (const TaskList &row : m_snapshot.lists) if (row.folderId == sourceFolderId && row.id != sourceId) remaining.append(row);
        std::sort(remaining.begin(), remaining.end(), listDisplayLess);
        for (int i = 0; i < remaining.size(); ++i) {
            if (remaining.at(i).sortOrder == i) continue;
            TaskList row = remaining.at(i);
            row.sortOrder = i; row.updatedAt = now;
            changes.groupSaves.append(row);
        }
    }
    return commit(&changes) ? folder.id : QString();
}
QString TaskStore::cloneList(const QString &id, const QString &mode)
{
    if (!ensureLoaded()) return QString();
    if (mode != QStringLiteral("active") && mode != QStringLiteral("all-preserve")
        && mode != QStringLiteral("all-reset")) {
        fail(QStringLiteral("复制模式无效"));
        return QString();
    }
    const TaskList *source = findList(id);
    if (id.isEmpty() || !source) { fail(QStringLiteral("清单不存在")); return QString(); }
    if (source->inbox) { fail(QStringLiteral("收集箱不可复制")); return QString(); }

    const QDateTime now = utcNow();
    EntityChanges changes;

    // 1) 新清单：名称加“ 副本”，保留 folder/icon/color/kind，默认未归档未置顶，插入源后。
    TaskList newList;
    newList.id = newUuid();
    {
        const QString suffix = QStringLiteral(" 副本");
        QString base = source->name;
        if (base.size() + suffix.size() > kListNameMaxLength)
            base = base.left(qMax(0, kListNameMaxLength - suffix.size()));
        newList.name = base + suffix;
    }
    newList.folderId = source->folderId;
    newList.kind = source->kind;
    newList.icon = source->icon;
    newList.color = source->color;
    newList.inbox = false;
    newList.archivedAtUtcMs = 0;
    newList.pinned = false;
    newList.createdAt = now; newList.updatedAt = now;
    newList.revision = 1; newList.serverRevision = 0;

    auto bumpListsAfterSource = [&](QVector<TaskList> rows) {
        std::sort(rows.begin(), rows.end(), listDisplayLess);
        int sourceIndex = -1;
        for (int i = 0; i < rows.size(); ++i)
            if (rows.at(i).id == source->id) { sourceIndex = i; break; }
        if (sourceIndex < 0) return;
        int previous = source->sortOrder;
        newList.sortOrder = previous + 1;
        previous = newList.sortOrder;
        for (int i = sourceIndex + 1; i < rows.size(); ++i) {
            TaskList value = rows.at(i);
            if (value.sortOrder <= previous) {
                value.sortOrder = previous + 1;
                value.updatedAt = now;
                changes.groupSaves.append(value);
            }
            previous = qMax(previous, value.sortOrder);
        }
    };
    if (source->folderId.isEmpty()) {
        // 顶层混合序列：排除 inbox，避免复制清单改动收集箱的固定顺序。
        QVector<TopLevelRow> rows;
        for (const TaskList &row : m_snapshot.lists)
            if (row.folderId.isEmpty() && !row.inbox) rows.append(TopLevelRow{&row, nullptr});
        for (const Folder &row : m_snapshot.folders) rows.append(TopLevelRow{nullptr, &row});
        std::sort(rows.begin(), rows.end(), topLevelLess);
        int sourceIndex = -1;
        for (int i = 0; i < rows.size(); ++i)
            if (rows.at(i).list && rows.at(i).list->id == source->id) { sourceIndex = i; break; }
        if (sourceIndex >= 0) {
            int previous = source->sortOrder;
            newList.sortOrder = previous + 1;
            previous = newList.sortOrder;
            for (int i = sourceIndex + 1; i < rows.size(); ++i) {
                const TopLevelRow &row = rows.at(i);
                const int current = row.list ? row.list->sortOrder : row.folder->sortOrder;
                if (current <= previous) {
                    const int next = previous + 1;
                    if (row.list) {
                        TaskList value = *row.list; value.sortOrder = next; value.updatedAt = now;
                        changes.groupSaves.append(value);
                    } else {
                        Folder value = *row.folder; value.sortOrder = next; value.updatedAt = now;
                        changes.folderSaves.append(value);
                    }
                    previous = next;
                } else {
                    previous = current;
                }
            }
        } else {
            newList.sortOrder = source->sortOrder + 1;
        }
    } else {
        QVector<TaskList> rows;
        for (const TaskList &row : m_snapshot.lists)
            if (row.folderId == source->folderId) rows.append(row);
        if (!rows.isEmpty()) bumpListsAfterSource(rows);
        else newList.sortOrder = source->sortOrder + 1;
    }
    changes.groupSaves.append(newList);
    const QString newListId = newList.id;

    // 2) 分区：新 UUID，保留名称与顺序。
    QHash<QString, QString> sectionMap;
    {
        QVector<Section> sourceSections;
        for (const Section &row : m_snapshot.sections) if (row.listId == source->id) sourceSections.append(row);
        std::sort(sourceSections.begin(), sourceSections.end(), [](const Section &a, const Section &b) {
            if (a.sortOrder != b.sortOrder) return a.sortOrder < b.sortOrder;
            return a.id < b.id;
        });
        for (const Section &section : sourceSections) {
            Section row = section;
            row.id = newUuid(); row.listId = newListId;
            row.createdAt = now; row.updatedAt = now; row.revision = 1; row.serverRevision = 0;
            sectionMap.insert(section.id, row.id);
            changes.sectionSaves.append(row);
        }
    }

    // 3) 选择要复制的非删除任务/笔记。
    const bool activeMode = mode == QStringLiteral("active");
    const bool resetMode = mode == QStringLiteral("all-reset");
    QSet<QString> selectedIds;
    for (const StoredEntity &stored : m_snapshot.entities) {
        const Entity &entity = stored.entity;
        if (entity.listId != source->id || entity.deleted) continue;
        if (activeMode && entity.kind == EntityKind::Task && entity.status != TaskStatus::Active) continue;
        selectedIds.insert(entity.id);
    }
    QHash<QString, const StoredEntity *> sourceById;
    for (const StoredEntity &stored : m_snapshot.entities) sourceById.insert(stored.entity.id, &stored);
    if (activeMode) {
        // 完成/放弃等被排除父级的整棵子树一并排除（只沿本清单内父级传播）。
        bool changed = true;
        while (changed) {
            changed = false;
            for (const StoredEntity &stored : m_snapshot.entities) {
                if (!selectedIds.contains(stored.entity.id)) continue;
                const QString parentId = stored.entity.parentId;
                if (parentId.isEmpty()) continue;
                const StoredEntity *parent = sourceById.value(parentId);
                if (!parent || parent->entity.listId != source->id) continue;
                if (!selectedIds.contains(parentId)) {
                    selectedIds.remove(stored.entity.id);
                    changed = true;
                }
            }
        }
    }

    // 父级先于子级排序，确保插入实体行时外键满足。
    QVector<const StoredEntity *> roots;
    QHash<QString, QVector<const StoredEntity *>> children;
    for (const StoredEntity &stored : m_snapshot.entities) {
        if (!selectedIds.contains(stored.entity.id)) continue;
        const QString &parentId = stored.entity.parentId;
        if (!parentId.isEmpty() && selectedIds.contains(parentId) && sourceById.contains(parentId))
            children[parentId].append(&stored);
        else
            roots.append(&stored);
    }
    const auto entityLess = [](const StoredEntity *a, const StoredEntity *b) {
        if (a->entity.sortOrder != b->entity.sortOrder) return a->entity.sortOrder < b->entity.sortOrder;
        if (a->entity.createdAt != b->entity.createdAt) return a->entity.createdAt < b->entity.createdAt;
        return a->entity.id < b->entity.id;
    };
    std::sort(roots.begin(), roots.end(), entityLess);
    for (auto it = children.begin(); it != children.end(); ++it)
        std::sort(it.value().begin(), it.value().end(), entityLess);
    QVector<const StoredEntity *> ordered;
    QSet<QString> visited;
    std::function<void(const StoredEntity *)> visit = [&](const StoredEntity *row) {
        if (!row || visited.contains(row->entity.id)) return;
        visited.insert(row->entity.id);
        ordered.append(row);
        for (const StoredEntity *child : children.value(row->entity.id)) visit(child);
    };
    for (const StoredEntity *root : roots) visit(root);
    for (const StoredEntity &stored : m_snapshot.entities)
        if (selectedIds.contains(stored.entity.id) && !visited.contains(stored.entity.id))
            visit(&stored);

    // 4) 标签缓存（复用已有标签，缺失时补建）。
    QHash<QString, Tag> tagCache;
    for (const Tag &tag : m_snapshot.tags) tagCache.insert(tag.normalizedName, tag);
    const auto tagForName = [&](const QString &raw, QString *error) -> Tag {
        const QString name = raw.trimmed();
        const QString normalized = name.toLower();
        if (tagCache.contains(normalized)) return tagCache.value(normalized);
        Tag tag;
        tag.id = newUuid(); tag.name = name; tag.normalizedName = normalized;
        tag.color = QString(); tag.revision = 1; tag.serverRevision = 0;
        changes.tagSaves.append(tag);
        tagCache.insert(normalized, tag);
        if (error) error->clear();
        return tag;
    };

    // 5) 克隆实体、检查项、提醒、标签关联、重复序列与附件元数据。
    QHash<QString, QString> entityMap;
    QHash<QString, TaskStatus> clonedStatus;
    QHash<QString, QString> seriesMap;
    QHash<QString, int> seriesAnchor;
    struct PendingAttachment { Attachment source; Attachment target; };
    QVector<PendingAttachment> pendingAttachments;

    for (const StoredEntity *sourceStored : ordered) {
        const Entity &src = sourceStored->entity;
        Entity dst;
        dst.id = newUuid();
        dst.kind = src.kind;
        dst.title = src.title;
        dst.body = src.body;
        dst.folderId = src.folderId;
        dst.listId = newListId;
        dst.sectionId = src.sectionId.isEmpty() ? QString() : sectionMap.value(src.sectionId);
        dst.parentId = (!src.parentId.isEmpty() && selectedIds.contains(src.parentId))
            ? entityMap.value(src.parentId) : QString();
        dst.sortOrder = src.sortOrder;
        dst.priority = src.priority;
        dst.status = src.status;
        dst.completed = src.completed;
        dst.completedAt = src.completedAt;
        dst.abandonedAt = src.abandonedAt;
        if (activeMode && dst.kind == EntityKind::Task) {
            dst.status = TaskStatus::Active;
            dst.completed = false; dst.completedAt = QDateTime();
            dst.abandonedAt = QDateTime();
        }
        if (resetMode && dst.status == TaskStatus::Completed) {
            dst.status = TaskStatus::Active;
            dst.completed = false; dst.completedAt = QDateTime();
        }
        dst.deleted = false; dst.deletedAt = QDateTime();
        dst.pinnedAt = src.pinnedAt;
        dst.pinnedOrder = 0;
        dst.startAt = src.startAt; dst.dueAt = src.dueAt;
        dst.allDayDate = src.allDayDate; dst.allDayEndDate = src.allDayEndDate;
        dst.timeZone = src.timeZone;
        dst.continuousReminder = src.continuousReminder;
        dst.createdAt = now; dst.updatedAt = now;
        // 不复制桌面投影外观。
        dst.color = NoteColor::Yellow; dst.geometry = QRect(); dst.zOrder = 0; dst.layer = NoteLayer::Normal;

        // 重复规则与 series：每个新清单使用独立 series 与 occurrence 凭证。
        QString rule = src.rrule;
        if (rule == QStringLiteral("none")) rule.clear();
        if (!rule.isEmpty() && !src.recurrenceSeriesId.isEmpty()) {
            const QString oldSeriesId = src.recurrenceSeriesId;
            QString newSeriesId = seriesMap.value(oldSeriesId);
            if (newSeriesId.isEmpty()) {
                const RecurrenceSeries *oldSeries = nullptr;
                for (const RecurrenceSeries &row : m_snapshot.recurrenceSeries)
                    if (row.id == oldSeriesId) { oldSeries = &row; break; }
                if (!oldSeries) { fail(QStringLiteral("重复序列不存在")); return QString(); }
                RecurrenceSeries series = *oldSeries;
                series.id = newUuid();
                series.createdAt = now; series.updatedAt = now;
                series.revision = 1; series.serverRevision = 0;
                changes.seriesSaves.append(series);
                seriesMap.insert(oldSeriesId, series.id);
                seriesAnchor.insert(series.id, series.anchorDay);
                newSeriesId = series.id;
                rule = series.rrule;
            }
            dst.recurrenceSeriesId = newSeriesId;
            dst.occurrenceKey = newUuid();
            dst.rrule = rule;
            dst.recurrence = recurrenceName(rule);
            dst.recurrenceCycle = src.recurrenceCycle;
        } else {
            dst.recurrenceSeriesId.clear(); dst.occurrenceKey.clear();
            dst.rrule.clear(); dst.recurrence = QStringLiteral("none"); dst.recurrenceCycle = 0;
        }

        // 检查项：新 UUID、保留文本/勾选/顺序。
        dst.checklist.clear();
        for (const ChecklistItem &srcItem : src.checklist) {
            ChecklistItem item = srcItem;
            item.id = newUuid(); item.entityId = dst.id;
            item.createdAt = now; item.updatedAt = now; item.revision = 1; item.serverRevision = 0;
            dst.checklist.append(item);
            changes.checklistSaves.append(item);
        }

        // 提醒：新 UUID；过去提醒写入本机防补发凭证，未来提醒保持未投递。
        dst.reminders.clear();
        for (const TaskReminder &srcReminder : src.reminders) {
            TaskReminder reminder = srcReminder;
            reminder.id = newUuid(); reminder.entityId = dst.id;
            reminder.revision = 1; reminder.serverRevision = 0;
            reminder.createdAt = now; reminder.updatedAt = now;
            const bool past = reminder.triggerAt.isValid() && reminder.triggerAt <= now;
            reminder.deliveredAt = past ? now : QDateTime();
            reminder.acknowledgedAt = QDateTime();
            dst.reminders.append(reminder);
            changes.reminderSaves.append(reminder);
            if (past) {
                ReminderDelivery delivery;
                delivery.reminderId = reminder.id; delivery.installationId = installationId();
                delivery.scheduledAt = reminder.triggerAt; delivery.deliveredAt = now;
                changes.deliverySeedSaves.append(delivery);
            }
        }
        const int primary = primaryReminderIndex(dst);
        dst.reminderAt = primary >= 0 ? dst.reminders.at(primary).triggerAt : QDateTime();
        dst.notifiedAt = primary >= 0 ? dst.reminders.at(primary).deliveredAt : QDateTime();

        // 标签：复用已有标签，关系使用新 UUID。
        dst.tags.clear();
        QStringList seenTags;
        for (const QString &raw : src.tags) {
            const QString normalized = raw.trimmed().toLower();
            if (normalized.isEmpty() || seenTags.contains(normalized)) continue;
            seenTags.append(normalized);
            const Tag tag = tagForName(raw, nullptr);
            dst.tags.append(tag.name);
            TaskTag link;
            link.id = newUuid(); link.entityId = dst.id; link.tagId = tag.id;
            link.revision = 1; link.serverRevision = 0;
            changes.taskTagSaves.append(link);
        }

        // 附件：生成新记录和独立受管路径，文件稍后在事务提交前复制。
        for (const Attachment &srcAttachment : m_snapshot.attachments) {
            if (srcAttachment.entityId != src.id) continue;
            Attachment attachment = srcAttachment;
            QString extension = attachmentcodec::attachmentStoredExtension(srcAttachment);
            if (extension.isEmpty()) extension = QStringLiteral("bin");
            QString relativePath;
            for (int attempt = 0; attempt < 8; ++attempt) {
                attachment.id = newUuid();
                relativePath = attachmentcodec::attachmentRelativePath(attachment.id, extension);
                Attachment probe;
                probe.relativePath = relativePath;
                const QString candidate = m_attachmentStore ? m_attachmentStore->filePath(probe) : QString();
                if (!m_attachmentStore || candidate.isEmpty() || !QFile::exists(candidate)) break;
                attachment.id.clear();
            }
            if (attachment.id.isEmpty()) { fail(QStringLiteral("无法分配附件存储名")); return QString(); }
            attachment.entityId = dst.id;
            attachment.relativePath = relativePath;
            attachment.localState = AttachmentFileState::Available;
            attachment.createdAt = now; attachment.verifiedAt = now;
            attachment.revision = 1; attachment.serverRevision = 0;
            changes.attachmentSaves.append(attachment);
            pendingAttachments.append(PendingAttachment{srcAttachment, attachment});
        }

        StoredEntity stored;
        stored.entity = dst;
        stored.revision = 0; stored.serverRevision = 0;
        stored.recurrenceAnchorDay = seriesAnchor.value(dst.recurrenceSeriesId, 0);
        QString validationError;
        if (!entitycodec::validate(dst, &validationError)) {
            fail(validationError.isEmpty() ? QStringLiteral("复制后的内容无效") : validationError);
            return QString();
        }
        entityMap.insert(src.id, dst.id);
        clonedStatus.insert(dst.id, dst.status);
        changes.saves.append(stored);
        addEvent(&changes, dst, QStringLiteral("created"), QString(), QVariant(), createdSnapshot(dst), now);
    }

    // 6) 重复生成凭证：仅复制作废/完成状态仍为 completed 的源实例，并映射到新实例。
    for (const RecurrenceLink &link : m_snapshot.recurrenceLinks) {
        const QString newSourceId = entityMap.value(link.sourceId);
        if (newSourceId.isEmpty()) continue;
        if (clonedStatus.value(newSourceId) != TaskStatus::Completed) continue;
        RecurrenceLink copy;
        copy.id = newUuid(); copy.sourceId = newSourceId;
        if (!link.nextId.isEmpty()) {
            const QString newNextId = entityMap.value(link.nextId);
            if (!newNextId.isEmpty()) { copy.nextId = newNextId; copy.nextRevision = 1; }
        }
        if (copy.nextId.isEmpty()) copy.nextRevision = 1;
        copy.revision = 1; copy.serverRevision = 0;
        changes.recurrenceLinkSaves.append(copy);
    }

    // 7) 复制附件受管文件；失败清理本次新文件，数据库不进入事务。
    QStringList createdFiles;
    const auto cleanupFiles = [this, &createdFiles]() {
        if (!m_attachmentStore) return;
        for (const QString &relativePath : createdFiles) {
            QString ignored;
            m_attachmentStore->removeFile(relativePath, &ignored);
        }
        createdFiles.clear();
    };
    if (!pendingAttachments.isEmpty()) {
        if (!m_attachmentStore) { fail(QStringLiteral("附件存储未初始化")); return QString(); }
        for (const PendingAttachment &pending : pendingAttachments) {
            QByteArray content;
            QString failure;
            if (!m_attachmentStore->readContent(pending.source, &content, &failure)) {
                cleanupFiles();
                fail(failure);
                return QString();
            }
            if (!m_attachmentStore->writeFile(pending.target.relativePath, content, &failure)) {
                cleanupFiles();
                fail(failure);
                return QString();
            }
            createdFiles.append(pending.target.relativePath);
        }
    }

    // 8) 一次事务提交全部新行。
    if (!commit(&changes, true)) {
        cleanupFiles();
        return QString();
    }
    return newListId;
}

bool TaskStore::deleteFolder(const QString &id)
{
    if (!ensureLoaded()) return false; if (!hasFolder(id) || id.isEmpty()) return fail(QStringLiteral("文件夹不存在"));
    EntityChanges changes; changes.folderRemovals.append(id); return commit(&changes, true);
}
QString TaskStore::createList(const QString &name, const QString &folderId, EntityKind kind,
                              const QString &icon, const QString &color)
{
    if (!ensureLoaded()) return QString(); if (!hasFolder(folderId)) { fail(QStringLiteral("文件夹不存在")); return QString(); }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kListNameMaxLength)
        { fail(QStringLiteral("清单名称必须为 1..%1 个字符").arg(kListNameMaxLength)); return QString(); }
    if (!isValidListIcon(icon)) { fail(QStringLiteral("清单图标超出长度限制")); return QString(); }
    if (!isValidListColor(color)) { fail(QStringLiteral("清单颜色必须为空或 #RRGGBB")); return QString(); }
    const QDateTime now = utcNow(); TaskList row; row.id = newUuid(); row.folderId = folderId; row.kind = kind;
    row.name = trimmed; row.icon = icon; row.color = color; row.sortOrder = nextListSortOrder(folderId);
    row.createdAt = now; row.updatedAt = now;
    // 名称+folder+kind+icon+color+容器尾部 sortOrder 在同一事务内创建，UI 无需 create 后二次 saveList。
    EntityChanges changes; changes.groupSaves.append(row); return commit(&changes) ? row.id : QString();
}
bool TaskStore::renameList(const QString &id, const QString &name)
{
    if (!ensureLoaded()) return false;
    if (id.isEmpty() || !hasGroup(id)) return fail(QStringLiteral("清单不存在"));
    for (TaskList row : m_snapshot.lists) if (row.id == id) {
        row.name = name; row.updatedAt = utcNow(); EntityChanges changes; changes.groupSaves.append(row); return commit(&changes);
    } return fail(QStringLiteral("清单不存在"));
}
bool TaskStore::setListFolder(const QString &id, const QString &folderId)
{
    // 转调 moveList：进入目标容器即分配容器末尾顺序，不保留可能与既有行碰撞的旧 sortOrder。
    return moveList(id, folderId);
}
bool TaskStore::deleteList(const QString &id)
{
    if (!ensureLoaded()) return false; if (id.isEmpty() || !hasGroup(id)) return fail(QStringLiteral("清单不存在"));
    for (const TaskList &list : m_snapshot.lists) if (list.id == id && list.inbox) return fail(QStringLiteral("系统 inbox 不可删除"));
    EntityChanges changes; changes.groupRemovals.append(id); return commit(&changes, true);
}
bool TaskStore::updateList(const QString &id, const QString &name, const QString &icon, const QString &color,
                           const QString &folderId)
{
    if (!ensureLoaded()) return false;
    const TaskList *existing = findList(id);
    if (id.isEmpty() || !existing) return fail(QStringLiteral("清单不存在"));
    if (existing->inbox) return fail(QStringLiteral("系统 inbox 不支持外观编辑"));
    if (!hasFolder(folderId)) return fail(QStringLiteral("文件夹不存在"));
    TaskList row = *existing;
    row.name = name; row.icon = icon; row.color = color;
    row.folderId = folderId;
    return saveList(row);
}
bool TaskStore::saveList(const TaskList &list)
{
    if (!ensureLoaded()) return false;
    const TaskList *existing = findList(list.id);
    if (!existing) return fail(QStringLiteral("清单不存在"));
    if (existing->inbox) return fail(QStringLiteral("系统 inbox 不支持外观编辑"));
    if (!list.folderId.isEmpty() && !hasFolder(list.folderId)) return fail(QStringLiteral("文件夹不存在"));
    // 旧草稿必须基于本 store 的当前快照；repository 还会核对实际数据库 revision。
    if (list.revision != existing->revision)
        return fail(QStringLiteral("清单已被其他操作修改，请重新加载"));
    TaskList row = *existing;                    // kind/inbox/归档状态以当前快照为准，调用方不可改
    row.name = list.name.trimmed();
    if (row.name == existing->name.trimmed()) row.name = existing->name; // 原名更新保留 v5 原文
    row.icon = list.icon; row.color = list.color;
    row.folderId = list.folderId; row.sortOrder = list.sortOrder;
    row.pinned = list.pinned;
    if (row.name.isEmpty()) return fail(QStringLiteral("清单名称不能为空"));
    // 长度上限只约束新建与真正改名；v5 历史长名称的原名更新照常放行。
    if (row.name != existing->name && row.name.size() > kListNameMaxLength)
        return fail(QStringLiteral("清单名称必须为 1..%1 个字符").arg(kListNameMaxLength));
    if (!isValidListIcon(row.icon)) return fail(QStringLiteral("清单图标超出长度限制"));
    if (!isValidListColor(row.color)) return fail(QStringLiteral("清单颜色必须为空或 #RRGGBB"));
    if (row.name == existing->name && row.icon == existing->icon && row.color == existing->color
        && row.folderId == existing->folderId && row.sortOrder == existing->sortOrder
        && row.pinned == existing->pinned) {
        m_lastError.clear(); return true;
    }
    row.updatedAt = utcNow();
    EntityChanges changes; changes.groupSaves.append(row); return commit(&changes);
}
bool TaskStore::setListArchived(const QString &id, bool archived)
{
    if (!ensureLoaded()) return false;
    const TaskList *existing = findList(id);
    if (id.isEmpty() || !existing) return fail(QStringLiteral("清单不存在"));
    if (existing->inbox) return fail(QStringLiteral("收集箱不可归档"));
    const bool currentlyArchived = existing->archivedAtUtcMs > 0;
    if (currentlyArchived == archived) { m_lastError.clear(); return true; }
    TaskList row = *existing;
    row.archivedAtUtcMs = archived ? utcMs(utcNow()) : 0;
    row.updatedAt = utcNow();
    // 只改清单行本身：groupsChanged/tasksReset 会让视图、提醒弹窗与桌面投影重验。
    EntityChanges changes; changes.groupSaves.append(row); return commit(&changes);
}
bool TaskStore::setListPinned(const QString &id, bool pinned)
{
    if (!ensureLoaded()) return false;
    const TaskList *existing = findList(id);
    if (id.isEmpty() || !existing) return fail(QStringLiteral("清单不存在"));
    if (existing->inbox) return fail(QStringLiteral("收集箱不可置顶"));
    if (existing->pinned == pinned) { m_lastError.clear(); return true; }
    TaskList row = *existing;
    row.pinned = pinned;
    row.updatedAt = utcNow();
    // 只切换置顶标记，保留原 sortOrder；排序按 pinned 优先在读取/显示层生效。
    EntityChanges changes; changes.groupSaves.append(row); return commit(&changes);
}
bool TaskStore::isListArchived(const QString &id) const
{
    const TaskList *list = findList(id);
    return list && list->archivedAtUtcMs > 0;
}
QSet<QString> TaskStore::archivedListIds() const
{
    QSet<QString> ids;
    for (const TaskList &row : m_snapshot.lists) if (row.archivedAtUtcMs > 0) ids.insert(row.id);
    return ids;
}
bool TaskStore::postponeOverdueTasks(const QStringList &ids, const QDate &today)
{
    if (!ensureLoaded()) return false;
    if (!today.isValid()) return fail(QStringLiteral("顺延日期非法"));
    QSet<QString> archived = archivedListIds();
    EntityChanges changes;
    int postponed = 0;
    for (const QString &id : ids) {
        const StoredEntity *stored = find(id);
        if (!stored) return fail(QStringLiteral("任务不存在"));
        const Entity &task = stored->entity;
        if (task.kind != EntityKind::Task || task.status != TaskStatus::Active || task.deleted) continue;
        if (archived.contains(task.listId)) continue;
        const QDate date = effectiveDate(task);
        if (!date.isValid() || date >= today) continue;
        Entity value = task;
        const qint64 days = date.daysTo(today);
        const auto shiftDate = [days](const QDateTime &when) {
            if (!when.isValid()) return QDateTime();
            return fromAppTime(toAppTime(when).addDays(days));
        };
        if (value.allDayDate.isValid()) value.allDayDate = value.allDayDate.addDays(days);
        if (value.allDayEndDate.isValid()) {                                  // 全天范围保持天数
            value.allDayEndDate = value.allDayEndDate.addDays(days);
            // 无效的结束日期等价于“单日”，越界时必须整体失败而不是静默丢掉范围。
            if (!entitycodec::validAllDayDate(value.allDayEndDate)) return fail(QStringLiteral("全天结束日期超出有效范围"));
        }
        if (value.dueAt.isValid()) value.dueAt = shiftDate(value.dueAt);
        if (value.startAt.isValid()) value.startAt = shiftDate(value.startAt);
        if (!prepareSave(value, &changes)) return false;               // 事务内统一提交，失败无部分成功
        ++postponed;
    }
    if (postponed == 0) { m_lastError.clear(); return true; }
    return commit(&changes);
}
bool TaskStore::moveEntityForDrop(const QString &sourceId, const QStringList &orderedIds,
                                  const QString &targetSection, const QDate &targetDate,
                                  bool pinned, bool detachParent, bool adjustDate, bool adjustPinned,
                                  const QString &targetParentId)
{
    if (!ensureLoaded()) return false;
    // orderedIds 逐 ID 从当前快照重读：不存在、重复或缺 source 整批拒绝，不落任何写入。
    if (sourceId.isEmpty() || orderedIds.isEmpty()) return fail(QStringLiteral("目标段顺序不能为空"));
    if (!targetParentId.isEmpty()) {
        if (detachParent || adjustDate || adjustPinned)
            return fail(QStringLiteral("设父拖动不能同时修改日期或置顶"));
        const StoredEntity *source = find(sourceId);
        const StoredEntity *parent = find(targetParentId);
        if (!source || !parent) return fail(QStringLiteral("源任务或父任务不存在"));
        const Entity &sourceEntity = source->entity;
        const Entity &parentEntity = parent->entity;
        const bool validSource = sourceEntity.kind == EntityKind::Task
            && sourceEntity.status == TaskStatus::Active && !sourceEntity.deleted;
        const bool validParent = parentEntity.kind == EntityKind::Task
            && parentEntity.status == TaskStatus::Active && !parentEntity.deleted;
        if (!validSource || !validParent)
            return fail(QStringLiteral("源任务和父任务都必须是未删除的进行中任务"));
        if (sourceEntity.listId != parentEntity.listId)
            return fail(QStringLiteral("子任务与父任务必须属于同一清单"));
        const TaskList *list = findList(parentEntity.listId);
        if (!list || list->archivedAtUtcMs > 0) return fail(QStringLiteral("父任务所属清单不可用"));
        // 可见行可能折叠或被筛选，必须沿完整快照祖先链防环。
        QSet<QString> ancestors;
        QString ancestorId = targetParentId;
        while (!ancestorId.isEmpty()) {
            if (ancestorId == sourceId)
                return fail(QStringLiteral("不能把任务移动到自身或其后代下"));
            if (ancestors.contains(ancestorId)) return fail(QStringLiteral("父任务层级存在循环"));
            ancestors.insert(ancestorId);
            const StoredEntity *ancestor = find(ancestorId);
            if (!ancestor) return fail(QStringLiteral("父任务层级不完整"));
            ancestorId = ancestor->entity.parentId;
        }
    }
    const TaskList *targetList = nullptr;
    if (targetSection.startsWith(QStringLiteral("list:"))) {
        targetList = findList(targetSection.mid(5));
        if (!targetList) return fail(QStringLiteral("目标清单不存在"));
        if (targetList->archivedAtUtcMs > 0) return fail(QStringLiteral("目标清单已归档"));
    }
    QSet<QString> seen;
    bool hasSource = false;
    for (const QString &id : orderedIds) {
        const StoredEntity *stored = id.isEmpty() ? nullptr : find(id);
        if (!stored) return fail(QStringLiteral("目标段任务不存在"));
        if (seen.contains(id)) return fail(QStringLiteral("目标段任务重复"));
        if (targetList && stored->entity.listId != targetList->id)
            return fail(QStringLiteral("目标段任务必须属于目标清单"));
        seen.insert(id);
        if (id == sourceId) hasSource = true;
    }
    if (!hasSource) return fail(QStringLiteral("目标段必须包含拖动任务"));
    if (!targetParentId.isEmpty() && !seen.contains(targetParentId))
        return fail(QStringLiteral("目标段必须包含父任务"));
    // 只有真正跨时间分区才改期；同段排序的 targetDate 为空，保留段内其他合法日期。
    const QDate today = toAppTime(appNow()).date();
    const bool timeSection = TaskDrop::isTimeSection(targetSection);
    if (timeSection && adjustDate) {
        if (!today.isValid() || !targetDate.isValid()
            || TaskDrop::dateForSection(targetSection, today) != targetDate)
            return fail(QStringLiteral("目标日期与时间分区不一致"));
    } else if (targetDate.isValid()) {
        return fail(QStringLiteral("非改期拖动不能指定目标日期"));
    }
    if (adjustPinned && targetSection == QStringLiteral("pinned") && !pinned)
        return fail(QStringLiteral("置顶分区的目标必须保持置顶"));

    const QDateTime now = utcNow();
    EntityChanges changes;
    bool changed = false;
    for (int i = 0; i < orderedIds.size(); ++i) {
        const QString &id = orderedIds.at(i);
        const StoredEntity *stored = find(id);                  // 上面已校验存在
        Entity value = stored->entity;                          // 快照 StoredEntity，非陈旧草稿
        bool rowChanged = value.sortOrder != i;
        if (id == sourceId) {
            if (adjustPinned) {
                if (pinned && !value.pinnedAt.isValid()) value.pinnedAt = now;   // 新置顶取当前时刻
                else if (!pinned && value.pinnedAt.isValid()) value.pinnedAt = QDateTime();   // 离开置顶分区
                if (value.pinnedAt != stored->entity.pinnedAt) value.pinnedOrder = 0;
            }
            if (detachParent && !value.parentId.isEmpty()) value.parentId.clear();
            if (!targetParentId.isEmpty()) value.parentId = targetParentId;
            if (timeSection && adjustDate) {
                const QDate from = effectiveDate(value);
                if (!from.isValid()) return fail(QStringLiteral("无有效日期的任务不能拖入时间分区"));
                const qint64 days = from.daysTo(targetDate);     // 同段重排时 days==0，日期不动
                const auto shiftDate = [days](const QDateTime &when) {
                    if (!when.isValid()) return QDateTime();
                    return fromAppTime(toAppTime(when).addDays(days));
                };
                if (value.allDayDate.isValid()) value.allDayDate = value.allDayDate.addDays(days);
                if (value.allDayEndDate.isValid()) {                              // 全天范围保持天数
                    value.allDayEndDate = value.allDayEndDate.addDays(days);
                    // 无效的结束日期等价于“单日”，越界时必须整批拒绝而不是静默丢掉范围。
                    if (!entitycodec::validAllDayDate(value.allDayEndDate))
                        return fail(QStringLiteral("全天结束日期超出有效范围"));
                }
                if (value.dueAt.isValid()) value.dueAt = shiftDate(value.dueAt);
                if (value.startAt.isValid()) value.startAt = shiftDate(value.startAt);
            }
            rowChanged = rowChanged || value.pinnedAt != stored->entity.pinnedAt
                || value.pinnedOrder != stored->entity.pinnedOrder
                || value.parentId != stored->entity.parentId || value.allDayDate != stored->entity.allDayDate
                || value.allDayEndDate != stored->entity.allDayEndDate
                || value.startAt != stored->entity.startAt || value.dueAt != stored->entity.dueAt;
        }
        if (!rowChanged) continue;                               // 位置与内容都未变就不写
        value.sortOrder = i;
        if (!prepareSave(value, &changes)) return false;         // 单事务，失败无部分成功
        changed = true;
    }
    if (!changed) { m_lastError.clear(); return true; }          // 幂等：无实际变化零写入
    return commit(&changes);
}
bool TaskStore::moveEntityForTreeDrop(const QString &sourceId, const QString &targetId,
                                      const QString &placement, const QString &mode,
                                      const QString &listId, const QString &sectionId,
                                      const QString &expectedDropVersion)
{
    if (!ensureLoaded()) return false;
    // 快照版本检查先于一切业务判定：陈旧请求一律 409 语义（零写入）。
    if (!expectedDropVersion.isNull() && expectedDropVersion != dropVersion())
        return fail(QStringLiteral("拖放快照已变化，请刷新后重试。"));
    if (mode != QStringLiteral("manual") && mode != QStringLiteral("siblings") && mode != QStringLiteral("pinned"))
        return fail(QStringLiteral("拖放模式无效"));
    if (placement != QStringLiteral("before") && placement != QStringLiteral("after")
        && placement != QStringLiteral("inside") && placement != QStringLiteral("section"))
        return fail(QStringLiteral("拖放落点无效"));

    const StoredEntity *sourceStored = find(sourceId);
    if (!sourceStored) return fail(QStringLiteral("源任务不存在"));
    const Entity &source = sourceStored->entity;
    const auto listUsable = [this](const QString &id) {
        const TaskList *list = findList(id);
        return list && list->archivedAtUtcMs == 0;
    };
    if (source.deleted || !listUsable(source.listId))
        return fail(QStringLiteral("回收站或已归档清单中的内容不能拖放"));

    const bool after = placement == QStringLiteral("after");
    const QDateTime now = utcNow();
    QHash<QString, Entity> drafts;
    const auto draft = [this, &drafts](const QString &id) -> Entity & {
        auto it = drafts.find(id);
        if (it == drafts.end()) it = drafts.insert(id, find(id)->entity);
        return it.value();
    };
    // 普通兄弟域：非根按 (parentId, listId)，根按 (parentId 空, listId, sectionId)。
    const auto sameDomain = [](const Entity &a, const Entity &b) {
        if (a.parentId != b.parentId || a.listId != b.listId) return false;
        return !a.parentId.isEmpty() || a.sectionId == b.sectionId;
    };
    const auto inDomain = [](const Entity &candidate, const Entity &domain) {
        if (candidate.deleted || candidate.parentId != domain.parentId
            || candidate.listId != domain.listId) return false;
        return !domain.parentId.isEmpty() || candidate.sectionId == domain.sectionId;
    };
    // 与 Web 默认手动序一致：sortOrder 升序，createdAt 降序，id 升序打破并列。
    const auto domainLess = [](const Entity &a, const Entity &b) {
        if (a.sortOrder != b.sortOrder) return a.sortOrder < b.sortOrder;
        if (a.createdAt != b.createdAt) return a.createdAt > b.createdAt;
        return a.id < b.id;
    };
    const auto domainIds = [this, &inDomain, &domainLess](const Entity &domainEntity) {
        QVector<const Entity *> rows;
        for (const StoredEntity &row : m_snapshot.entities)
            if (inDomain(row.entity, domainEntity)) rows.append(&row.entity);
        std::sort(rows.begin(), rows.end(), [&domainLess](const Entity *a, const Entity *b) {
            return domainLess(*a, *b);
        });
        QStringList ids;
        for (const Entity *row : rows) ids.append(row->id);
        return ids;
    };
    const auto placeRelative = [](QStringList *ids, const QString &src, const QString &tgt, bool placeAfter) {
        ids->removeAll(src);
        const int at = ids->indexOf(tgt);
        if (at < 0) return false;
        ids->insert(placeAfter ? at + 1 : at, src);
        return true;
    };

    // 收集 source 整棵分支（含 source）；用 visited 防异常旧数据死循环。
    QHash<QString, QStringList> childrenByParent;
    for (const StoredEntity &row : m_snapshot.entities)
        if (!row.entity.parentId.isEmpty()) childrenByParent[row.entity.parentId].append(row.entity.id);
    QStringList branch;
    {
        QSet<QString> seenIds;
        QStringList pending; pending.append(sourceId); seenIds.insert(sourceId);
        while (!pending.isEmpty()) {
            const QString id = pending.takeLast();
            branch.append(id);
            for (const QString &child : childrenByParent.value(id)) {
                if (seenIds.contains(child)) continue;
                seenIds.insert(child);
                pending.append(child);
            }
        }
    }
    // 整棵分支同步到目标分区的 sectionId：跳过回收站成员及跨清单异常成员，绝不动 sortOrder/parentId。
    const auto syncBranchSection = [this, &draft, &branch, &sourceId](const QString &targetListId,
                                                                      const QString &targetSectionId) {
        for (const QString &id : branch) {
            const Entity &member = find(id)->entity;
            if (member.listId == targetListId && (id == sourceId || !member.deleted))
                draft(id).sectionId = targetSectionId;
        }
    };

    if (mode == QStringLiteral("pinned")) {
        if (placement != QStringLiteral("before") && placement != QStringLiteral("after"))
            return fail(QStringLiteral("置顶模式仅支持前后排序"));
        const auto pinnedLess = [](const Entity &a, const Entity &b) {
            const int ag = a.pinnedOrder == 0 ? 0 : 1, bg = b.pinnedOrder == 0 ? 0 : 1;
            if (ag != bg) return ag < bg;
            if (ag == 0) {
                if (a.pinnedAt != b.pinnedAt) return a.pinnedAt > b.pinnedAt;
                return a.id < b.id;
            }
            if (a.pinnedOrder != b.pinnedOrder) return a.pinnedOrder < b.pinnedOrder;
            if (a.pinnedAt != b.pinnedAt) return a.pinnedAt > b.pinnedAt;
            return a.id < b.id;
        };
        QVector<const Entity *> closure;
        for (const StoredEntity &row : m_snapshot.entities) {
            const Entity &e = row.entity;
            if (!e.pinnedAt.isValid() || !e.parentId.isEmpty() || e.status != TaskStatus::Active
                || e.deleted || !listUsable(e.listId)) continue;
            closure.append(&e);
        }
        std::sort(closure.begin(), closure.end(), [&pinnedLess](const Entity *a, const Entity *b) {
            return pinnedLess(*a, *b);
        });
        QSet<QString> members;
        QStringList ids;
        for (const Entity *row : closure) { members.insert(row->id); ids.append(row->id); }
        if (!members.contains(sourceId) || !members.contains(targetId))
            return fail(QStringLiteral("只能排序活动中未归档的置顶根任务，归档、回收或已完成项不可排"));
        if (sourceId == targetId) { m_lastError.clear(); return true; }
        if (!placeRelative(&ids, sourceId, targetId, after))
            return fail(QStringLiteral("置顶目标顺序已变化，请刷新后重试"));
        for (int i = 0; i < ids.size(); ++i)
            draft(ids.at(i)).pinnedOrder = i + 1;   // 手排正数 1..n；只提交 pinnedOrder 变化行
    } else if (mode == QStringLiteral("siblings")) {
        if (placement != QStringLiteral("before") && placement != QStringLiteral("after"))
            return fail(QStringLiteral("同级模式仅支持前后排序"));
        const StoredEntity *targetStored = find(targetId);
        if (!targetStored || targetStored->entity.deleted || !listUsable(targetStored->entity.listId))
            return fail(QStringLiteral("目标不存在或不可排序"));
        const Entity &target = targetStored->entity;
        if (!sameDomain(source, target))
            return fail(QStringLiteral("只能在同一真实兄弟范围内排序"));
        if (sourceId == targetId) { m_lastError.clear(); return true; }
        QStringList ids = domainIds(target);
        if (!placeRelative(&ids, sourceId, targetId, after))
            return fail(QStringLiteral("目标兄弟顺序已变化，请刷新后重试"));
        for (int i = 0; i < ids.size(); ++i)
            draft(ids.at(i)).sortOrder = i;
    } else {
        // mode == manual
        if (placement == QStringLiteral("before") || placement == QStringLiteral("after")) {
            const StoredEntity *targetStored = find(targetId);
            if (!targetStored || targetStored->entity.deleted || !listUsable(targetStored->entity.listId))
                return fail(QStringLiteral("目标不存在或不可排序"));
            const Entity &target = targetStored->entity;
            if (source.listId != target.listId)
                return fail(QStringLiteral("拖放不支持跨普通清单移动"));
            if (!target.parentId.isEmpty()) {
                // 子目标：严格真实同父兄弟，绝不隐式右移设父或改分区。
                if (source.parentId != target.parentId)
                    return fail(QStringLiteral("前后落点只能调整真实同父兄弟顺序，移动父子关系请使用移入或移到分区"));
            } else {
                // 根目标：source 也必须为根（不隐式脱离父）；允许同清单看板跨分区并同步整棵分支 sectionId。
                if (!source.parentId.isEmpty())
                    return fail(QStringLiteral("不能以排到根任务旁边的方式脱离父任务，请使用移到分区落点"));
            }
            if (sourceId == targetId) { m_lastError.clear(); return true; }
            if (target.parentId.isEmpty()) syncBranchSection(target.listId, target.sectionId);
            Entity domainContext = target;
            if (!domainContext.parentId.isEmpty()) domainContext.sectionId.clear();   // 子域按 (parentId, listId)
            QStringList ids = domainIds(domainContext);
            if (!placeRelative(&ids, sourceId, targetId, after))
                return fail(QStringLiteral("目标兄弟顺序已变化，请刷新后重试"));
            for (int i = 0; i < ids.size(); ++i)
                draft(ids.at(i)).sortOrder = i;
        } else if (placement == QStringLiteral("section")) {
            // 看板真实分区落点：忽略 targetId，追加为目标容器末尾的根。
            const QString targetListId = listId;
            const QString targetSectionId = sectionId;
            if (targetListId.isEmpty() || targetListId != source.listId)
                return fail(QStringLiteral("拖放不支持跨普通清单移动"));
            if (!listUsable(targetListId))
                return fail(QStringLiteral("目标清单不存在或已归档"));
            if (!targetSectionId.isEmpty()) {
                bool sectionFound = false;
                for (const Section &section : m_snapshot.sections) {
                    if (section.id == targetSectionId && section.listId == targetListId) {
                        sectionFound = true; break;
                    }
                }
                if (!sectionFound) return fail(QStringLiteral("目标分区不存在或不属于目标清单"));
            }
            // 先改归属，再以排除 source 的目标根域末尾追加 source，避免把 source 原位重复插入。
            Entity sourceDomain = source;
            sourceDomain.parentId.clear(); sourceDomain.sectionId = targetSectionId;
            QStringList ids = domainIds(sourceDomain);
            ids.removeAll(sourceId);
            ids.append(sourceId);
            syncBranchSection(targetListId, targetSectionId);
            draft(sourceId).parentId.clear();
            draft(sourceId).listId = targetListId;
            for (int i = 0; i < ids.size(); ++i)
                draft(ids.at(i)).sortOrder = i;
        } else {
            // placement == inside：同清单整树设父，先沿完整祖先链防环。
            const StoredEntity *targetStored = find(targetId);
            if (!targetStored || targetStored->entity.deleted || !listUsable(targetStored->entity.listId))
                return fail(QStringLiteral("目标父项不存在或不可用"));
            const Entity &target = targetStored->entity;
            if (source.listId != target.listId)
                return fail(QStringLiteral("移入父子只能在同一清单内进行"));
            if (source.kind != EntityKind::Task || target.kind != EntityKind::Task)
                return fail(QStringLiteral("笔记不能作为子任务或父任务"));
            if (source.status != TaskStatus::Active || target.status != TaskStatus::Active)
                return fail(QStringLiteral("只能在未删除的进行中任务之间建立父子关系"));
            QSet<QString> ancestors;
            QString ancestorId = targetId;
            while (!ancestorId.isEmpty()) {
                if (ancestorId == sourceId)
                    return fail(QStringLiteral("不能把任务移动到自身或其后代下"));
                if (ancestors.contains(ancestorId))
                    return fail(QStringLiteral("父任务层级存在循环"));
                ancestors.insert(ancestorId);
                const StoredEntity *ancestor = find(ancestorId);
                if (!ancestor) return fail(QStringLiteral("父任务层级不完整"));
                ancestorId = ancestor->entity.parentId;
            }

            Entity domainContext = target;
            domainContext.parentId = target.id;   // 目标直接子项域：(parentId=target.id, listId)
            QStringList ids = domainIds(domainContext);
            ids.removeAll(sourceId);
            ids.append(sourceId);               // 追加到目标直接子项末尾
            syncBranchSection(target.listId, target.sectionId);
            draft(sourceId).parentId = target.id;
            draft(sourceId).listId = target.listId;
            for (int i = 0; i < ids.size(); ++i)
                draft(ids.at(i)).sortOrder = i;
        }
    }

    // 汇总字段级 diff：只有归属/排序字段真实变化的行才保存，避免重复行与多余 revision 推进。
    EntityChanges changes;
    QStringList draftIds;
    for (auto it = drafts.constBegin(); it != drafts.constEnd(); ++it) draftIds.append(it.key());
    std::sort(draftIds.begin(), draftIds.end());
    for (const QString &id : draftIds) {
        const StoredEntity *original = find(id);
        const Entity before = original->entity;
        const Entity afterValue = drafts.value(id);
        const bool sortChanged = before.sortOrder != afterValue.sortOrder;
        const bool pinOrderChanged = before.pinnedOrder != afterValue.pinnedOrder;
        const bool parentChanged = before.parentId != afterValue.parentId;
        const bool sectionChanged = before.sectionId != afterValue.sectionId;
        const bool listChanged = before.listId != afterValue.listId;
        if (!sortChanged && !pinOrderChanged && !parentChanged && !sectionChanged && !listChanged) continue;

        QString validationError;
        if (!entitycodec::validate(afterValue, &validationError)) return fail(validationError);
        if (!afterValue.sectionId.isEmpty()) {
            bool sectionOk = false;
            for (const Section &section : m_snapshot.sections)
                if (section.id == afterValue.sectionId && section.listId == afterValue.listId) sectionOk = true;
            if (!sectionOk) return fail(QStringLiteral("section 必须属于任务所在清单"));
        }
        if (!afterValue.parentId.isEmpty()) {
            const StoredEntity *parent = find(afterValue.parentId);
            if (!parent || afterValue.parentId == afterValue.id || parent->entity.listId != afterValue.listId)
                return fail(QStringLiteral("父任务不存在或跨清单"));
        }

        StoredEntity row = *original;
        row.entity = afterValue; row.entity.updatedAt = now;
        changes.saves.append(row);
        if (sortChanged) addEvent(&changes, row.entity, QStringLiteral("changed"), QStringLiteral("sortOrder"),
                                  QString::number(before.sortOrder), QString::number(afterValue.sortOrder), now);
        if (pinOrderChanged) addEvent(&changes, row.entity, QStringLiteral("changed"), QStringLiteral("pinnedOrder"),
                                      QString::number(before.pinnedOrder), QString::number(afterValue.pinnedOrder), now);
        if (parentChanged) addEvent(&changes, row.entity, QStringLiteral("changed"), QStringLiteral("parent"),
                                    idValue(before.parentId), idValue(afterValue.parentId), now);
        if (sectionChanged) addEvent(&changes, row.entity, QStringLiteral("changed"), QStringLiteral("section"),
                                     idValue(before.sectionId), idValue(afterValue.sectionId), now);
        if (listChanged) addEvent(&changes, row.entity, QStringLiteral("changed"), QStringLiteral("list"),
                                  idValue(before.listId), idValue(afterValue.listId), now);
    }
    if (changes.saves.isEmpty()) { m_lastError.clear(); return true; }
    if (!commit(&changes)) {
        // 保留仓库 CAS 冲突文案供 Web 映射 409；其余底层错误归一为安全文案，避免 SQL/路径外泄。
        if (!m_lastError.endsWith(QStringLiteral("已被其他操作修改，请重新加载")))
            m_lastError = QStringLiteral("拖放保存失败，请重试。");
        return false;
    }
    return true;
}
QString TaskStore::createSection(const QString &listId, const QString &name)
{
    if (!ensureLoaded()) return QString(); if (listId.isEmpty() || !hasGroup(listId)) { fail(QStringLiteral("清单不存在")); return QString(); }
    for (const TaskList &list : m_snapshot.lists) if (list.id == listId && list.inbox) {
        fail(QStringLiteral("系统 inbox 不支持 section")); return QString();
    }
    const QDateTime now = utcNow(); Section row; row.id = newUuid(); row.listId = listId; row.name = name; row.createdAt = now; row.updatedAt = now;
    EntityChanges changes; changes.sectionSaves.append(row); return commit(&changes) ? row.id : QString();
}
bool TaskStore::renameSection(const QString &id, const QString &name)
{
    if (!ensureLoaded()) return false;
    if (id.isEmpty() || !hasSection(id)) return fail(QStringLiteral("section 不存在"));
    for (Section row : m_snapshot.sections) if (row.id == id) {
        row.name = name; row.updatedAt = utcNow(); EntityChanges changes; changes.sectionSaves.append(row); return commit(&changes);
    } return fail(QStringLiteral("section 不存在"));
}
bool TaskStore::deleteSection(const QString &id)
{
    if (!ensureLoaded()) return false; if (id.isEmpty() || !hasSection(id)) return fail(QStringLiteral("section 不存在"));
    EntityChanges changes; changes.sectionRemovals.append(id); return commit(&changes, true);
}

QString TaskStore::addChecklistItem(const QString &entityId, const QString &text)
{
    Entity value = entity(entityId); if (value.id.isEmpty()) { fail(QStringLiteral("任务不存在")); return QString(); }
    ChecklistItem row; row.text = text; value.checklist.append(row);
    if (!saveTask(value)) return QString();
    return entity(entityId).checklist.isEmpty() ? QString() : entity(entityId).checklist.last().id;
}
bool TaskStore::setChecklistDone(const QString &itemId, bool done)
{
    const ChecklistItem *item = findChecklistItem(itemId); if (!item) return fail(QStringLiteral("清单项不存在"));
    Entity value = entity(item->entityId); for (ChecklistItem &row : value.checklist) if (row.id == itemId) row.done = done;
    return saveTask(value);
}
bool TaskStore::setChecklistText(const QString &itemId, const QString &text)
{
    const ChecklistItem *item = findChecklistItem(itemId); if (!item) return fail(QStringLiteral("清单项不存在"));
    Entity value = entity(item->entityId); for (ChecklistItem &row : value.checklist) if (row.id == itemId) row.text = text;
    return saveTask(value);
}
bool TaskStore::removeChecklistItem(const QString &itemId)
{
    const ChecklistItem *item = findChecklistItem(itemId); if (!item) return fail(QStringLiteral("清单项不存在"));
    Entity value = entity(item->entityId);
    for (int i = 0; i < value.checklist.size(); ++i) if (value.checklist.at(i).id == itemId) { value.checklist.remove(i); break; }
    return saveTask(value);
}

TaskReminder TaskStore::addReminder(const QString &entityId, const QDateTime &triggerAt)
{
    Entity value = entity(entityId); if (value.id.isEmpty()) { fail(QStringLiteral("任务不存在")); return TaskReminder(); }
    TaskReminder row; row.triggerAt = triggerAt.toUTC(); value.reminders.append(row);
    if (!saveTask(value)) return TaskReminder();
    const QVector<TaskReminder> saved = reminders(entityId);
    return saved.isEmpty() ? TaskReminder() : saved.last();
}
bool TaskStore::removeReminder(const QString &reminderId)
{
    const TaskReminder *reminder = findReminder(reminderId); if (!reminder) return fail(QStringLiteral("提醒不存在"));
    Entity value = entity(reminder->entityId);
    for (int i = 0; i < value.reminders.size(); ++i) if (value.reminders.at(i).id == reminderId) { value.reminders.remove(i); break; }
    // 直接编辑多提醒数组，保持 reminderAt 与旧门面一致，由 prepareSave 重算。
    return saveTask(value);
}
bool TaskStore::isReminderDelivered(const QString &reminderId) const
{
    for (const ReminderDelivery &row : m_snapshot.reminderDeliveries)
        if (row.reminderId == reminderId && row.installationId == installationId()) return true;
    return false;
}
bool TaskStore::markReminderDelivered(const QString &reminderId, const QDateTime &expectedTrigger, const QDateTime &now)
{
    if (!ensureLoaded()) return false; const TaskReminder *reminder = findReminder(reminderId);
    if (!reminder || !now.isValid() || reminder->triggerAt != expectedTrigger || expectedTrigger > now
        || isReminderDelivered(reminderId)) return false;
    const Entity current = entity(reminder->entityId);
    // 归档清单的任务不提醒：即使 UI 门面漏检，Repository SQL 也是权威闸门。
    if (current.kind != EntityKind::Task || current.status != TaskStatus::Active || current.deleted
        || isListArchived(current.listId)) return false;
    ReminderDelivery delivery; delivery.reminderId = reminderId; delivery.installationId = installationId();
    delivery.scheduledAt = expectedTrigger; delivery.deliveredAt = now;
    EntityChanges changes; changes.deliverySaves.append(delivery); return commit(&changes);
}
bool TaskStore::markReminderNotified(const QString &entityId, const QDateTime &expectedReminder, const QDateTime &now)
{
    if (!ensureLoaded()) return false;
    const Entity current = entity(entityId);
    if (current.kind != EntityKind::Task || current.status != TaskStatus::Active || current.deleted
        || isListArchived(current.listId)) return false;
    const int primary = primaryReminderIndex(current);
    if (primary < 0) return false;
    return markReminderDelivered(current.reminders.at(primary).id, expectedReminder, now);
}
bool TaskStore::isReminderAcknowledged(const QString &reminderId) const
{
    for (const ReminderDelivery &row : m_snapshot.reminderDeliveries)
        if (row.reminderId == reminderId && row.installationId == installationId())
            return row.acknowledgedAt.isValid();
    return false;
}
bool TaskStore::repeatReminderDelivered(const QString &reminderId, const QDateTime &expectedDeliveredAt,
                                        const QDateTime &now)
{
    if (!ensureLoaded() || !now.isValid() || !expectedDeliveredAt.isValid()) return false;
    const TaskReminder *reminder = findReminder(reminderId);
    if (!reminder || !reminder->triggerAt.isValid() || reminder->triggerAt > now) return false;
    if (!reminder->deliveredAt.isValid() || reminder->deliveredAt != expectedDeliveredAt) return false;
    if (reminder->acknowledgedAt.isValid()) return false;
    const Entity task = entity(reminder->entityId);
    if (task.kind != EntityKind::Task || task.status != TaskStatus::Active || task.deleted
        || isListArchived(task.listId) || !task.continuousReminder) return false;
    if (now > reminder->triggerAt.addSecs(30 * 60)) return false;
    if (now < expectedDeliveredAt.addSecs(30)) return false;
    ReminderDeliveryRepeat repeat;
    repeat.reminderId = reminderId; repeat.installationId = installationId();
    repeat.expectedDeliveredAt = expectedDeliveredAt; repeat.deliveredAt = now;
    EntityChanges changes; changes.deliveryRepeats.append(repeat);
    return commit(&changes);
}
bool TaskStore::acknowledgeReminder(const QString &reminderId, const QDateTime &now)
{
    if (!ensureLoaded() || !now.isValid()) return false;
    const TaskReminder *reminder = findReminder(reminderId);
    if (!reminder || !reminder->triggerAt.isValid() || !reminder->deliveredAt.isValid()
        || reminder->acknowledgedAt.isValid()) return false;
    const Entity task = entity(reminder->entityId);
    if (task.kind != EntityKind::Task || task.status != TaskStatus::Active || task.deleted
        || isListArchived(task.listId) || !task.continuousReminder) return false;
    ReminderDeliveryAck ack;
    ack.reminderId = reminderId; ack.installationId = installationId();
    ack.expectedDeliveredAt = reminder->deliveredAt; ack.acknowledgedAt = now;
    EntityChanges changes; changes.deliveryAcks.append(ack);
    return commit(&changes);
}
bool TaskStore::acknowledgeActiveReminder(const QString &reminderId, const QDateTime &now)
{
    if (reminderId.isEmpty()) return false;
    const QDateTime when = now.isValid() ? now : QDateTime::currentDateTimeUtc();
    QVector<TaskStore *> stores;
    for (TaskStore *store : activeStores()) if (store) stores.append(store);
    bool acknowledged = false;
    for (TaskStore *store : stores)
        if (store->acknowledgeReminder(reminderId, when)) acknowledged = true;
    return acknowledged;
}

DesktopNote TaskStore::desktopNote(const QString &entityId, const QString &device) const
{
    const QString wanted = device.isEmpty() ? deviceId() : device;
    for (const DesktopNote &row : m_snapshot.desktopNotes) if (row.entityId == entityId && row.deviceId == wanted) return row;
    return DesktopNote();
}
void TaskStore::applyDesktopFacade(Entity *task) const
{
    if (!task) return; const DesktopNote note = desktopNote(task->id);
    if (!note.id.isEmpty()) { task->color = note.color; task->geometry = note.geometry; task->zOrder = note.zOrder; task->layer = note.layer; }
}
bool TaskStore::saveDesktopNote(DesktopNote note)
{
    if (!ensureLoaded()) return false; if (!find(note.entityId)) return fail(QStringLiteral("桌面便签所属任务不存在"));
    if (note.deviceId.isEmpty()) note.deviceId = deviceId(); if (!isUuid(note.deviceId)) return fail(QStringLiteral("设备 id 非法"));
    DesktopNote existing = desktopNote(note.entityId, note.deviceId);
    if (!existing.id.isEmpty()) {
        if (!note.id.isEmpty() && note.id != existing.id) return fail(QStringLiteral("桌面便签 id 与任务/设备冲突"));
        note.id = existing.id; note.createdAt = existing.createdAt;
    } else { if (note.id.isEmpty()) note.id = newUuid(); if (!note.createdAt.isValid()) note.createdAt = utcNow(); }
    note.updatedAt = utcNow(); EntityChanges changes; changes.desktopNoteSaves.append(note); return commit(&changes);
}
bool TaskStore::saveDesktopState(const QString &entityId, NoteColor color, const QRect &geometry, int zOrder, NoteLayer layer, bool open)
{
    DesktopNote note = desktopNote(entityId); note.entityId = entityId; note.deviceId = deviceId(); note.color = color;
    note.geometry = geometry; note.zOrder = zOrder; note.layer = layer; note.open = open; return saveDesktopNote(note);
}
bool TaskStore::removeDesktopNote(const QString &entityId, const QString &device)
{
    const DesktopNote note = desktopNote(entityId, device); if (note.id.isEmpty()) return fail(QStringLiteral("桌面便签不存在"));
    EntityChanges changes; changes.desktopNoteRemovals.append(note.id); return commit(&changes);
}

Attachment TaskStore::importAttachment(const QString &entityId, const QString &sourcePath)
{
    if (!ensureLoaded()) return Attachment(); if (!find(entityId)) { fail(QStringLiteral("任务不存在")); return Attachment(); }
    if (!m_attachmentStore) { fail(QStringLiteral("附件存储未初始化")); return Attachment(); }
    QString failure; Attachment row = m_attachmentStore->importFile(entityId, sourcePath, nextAttachmentSortOrder(entityId), &failure);
    if (row.id.isEmpty()) { fail(failure); return Attachment(); }
    EntityChanges changes; changes.attachmentSaves.append(row); changes.touches.append(*find(entityId));
    addEvent(&changes, entity(entityId), QStringLiteral("attachment_added"), QStringLiteral("attachment"), QVariant(), row.id, utcNow());
    if (!commit(&changes)) { QString ignored; m_attachmentStore->removeFile(row.relativePath, &ignored); return Attachment(); }
    return row;
}
Attachment TaskStore::importAttachmentBytes(const QString &entityId, const QString &originalName,
                                            const QByteArray &bytes)
{
    if (!ensureLoaded()) return Attachment();
    const StoredEntity *stored = find(entityId);
    if (!stored) { fail(QStringLiteral("任务不存在")); return Attachment(); }
    if (stored->entity.deleted) { fail(QStringLiteral("回收站中的任务不能添加附件")); return Attachment(); }
    if (isListArchived(stored->entity.listId)) { fail(QStringLiteral("归档清单中的任务不能添加附件")); return Attachment(); }
    if (!m_attachmentStore) { fail(QStringLiteral("附件存储未初始化")); return Attachment(); }
    QString failure; Attachment row = m_attachmentStore->importContent(entityId, originalName, bytes,
        nextAttachmentSortOrder(entityId), &failure);
    if (row.id.isEmpty()) { fail(failure); return Attachment(); }
    EntityChanges changes; changes.attachmentSaves.append(row); changes.touches.append(*stored);
    addEvent(&changes, entity(entityId), QStringLiteral("attachment_added"), QStringLiteral("attachment"), QVariant(), row.id, utcNow());
    if (!commit(&changes)) { QString ignored; m_attachmentStore->removeFile(row.relativePath, &ignored); return Attachment(); }
    return row;
}
void TaskStore::setAttachmentOpener(std::function<bool(const QString &)> opener)
{
    if (!m_attachmentStore) m_attachmentStore.reset(new AttachmentStore(dataDirPath()));
    m_attachmentStore->setOpener(std::move(opener));
}
bool TaskStore::removeAttachment(const QString &entityId, const QString &attachmentId)
{
    if (!ensureLoaded()) return false; const Attachment *row = findAttachment(attachmentId);
    if (!row || row->entityId != entityId) return fail(QStringLiteral("附件不存在"));
    EntityChanges changes; changes.attachmentRemovals.append(*row); changes.touches.append(*find(entityId));
    addEvent(&changes, entity(entityId), QStringLiteral("attachment_removed"), QStringLiteral("attachment"), row->id, QVariant(), utcNow());
    return commit(&changes);
}
bool TaskStore::refreshAttachmentState(const QString &attachmentId)
{
    const Attachment *found = findAttachment(attachmentId); if (!found || !m_attachmentStore) return fail(QStringLiteral("附件不存在"));
    Attachment row = *found; QByteArray content; QString failure;
    const bool readable = m_attachmentStore->readContent(row, &content, &failure);
    row.localState = readable ? AttachmentFileState::Available
        : (!QFile::exists(m_attachmentStore->filePath(row)) ? AttachmentFileState::Missing : AttachmentFileState::Corrupt);
    row.verifiedAt = utcNow(); EntityChanges changes; changes.attachmentSaves.append(row); return commit(&changes);
}
bool TaskStore::openAttachment(const QString &attachmentId)
{
    const Attachment *found = findAttachment(attachmentId);
    if (!found || !m_attachmentStore) return fail(QStringLiteral("附件不存在"));
    Attachment row = *found;
    QString failure;
    // 1.3.0 初版曾把受管文件写成 UUID_txt。首次打开旧附件时，在同一目录
    // 原子改名为 UUID.txt 并更新元数据；失败则恢复旧文件名，不覆盖任何现有文件。
    if (attachmentcodec::isLegacyAttachmentRelativePath(row)) {
        QByteArray verifiedContent;
        if (!m_attachmentStore->readContent(row, &verifiedContent, &failure)) {
            refreshAttachmentState(attachmentId);
            return fail(failure);
        }
        const QString legacyPath = row.relativePath;
        row.relativePath = attachmentcodec::attachmentRelativePath(
            row.id, attachmentcodec::attachmentStoredExtension(row));
        if (!m_attachmentStore->renameManagedFile(legacyPath, row.relativePath, &failure))
            return fail(failure);
        EntityChanges changes; changes.attachmentSaves.append(row);
        if (!commit(&changes)) {
            const QString commitFailure = m_lastError;
            QString rollbackFailure;
            if (!m_attachmentStore->renameManagedFile(row.relativePath, legacyPath, &rollbackFailure))
                return fail(commitFailure + QStringLiteral("；附件文件名回滚失败：") + rollbackFailure);
            return fail(commitFailure);
        }
    }
    if (!m_attachmentStore->openWithDefaultProgram(row, &failure)) {
        refreshAttachmentState(attachmentId);
        return fail(failure);
    }
    m_lastError.clear(); return true;
}
bool TaskStore::copyAttachmentTo(const QString &attachmentId, const QString &destinationPath)
{
    const Attachment *row = findAttachment(attachmentId); if (!row || !m_attachmentStore) return fail(QStringLiteral("附件不存在"));
    QString failure; if (!m_attachmentStore->copyTo(*row, destinationPath, &failure)) { refreshAttachmentState(attachmentId); return fail(failure); }
    m_lastError.clear(); return true;
}

QVector<EntityEvent> TaskStore::events(const QString &entityId)
{
    if (!ensureLoaded()) return QVector<EntityEvent>();
    QString failure;
    const QVector<EntityEvent> result = m_repository.eventsFor(entityId, &failure);
    if (!failure.isEmpty()) { fail(failure); return QVector<EntityEvent>(); }
    m_lastError.clear(); return result;
}

// 统计口径（全部基于事件日志，永久删除后事件仍在，计数不回退）：
// - tasksCreated / notesCreated：出现过 created 事件的实体按 kind 去重计数；
//   kind 取创建时事件里的类型，之后 convertKind 不回溯调整。
// - tasksCompleted：发生过 active/abandoned -> completed 状态事件的不同 Task 数；
//   完成后再打开、再次完成只计一次。
// - firstTaskAt：最早一个 Task created 事件的 occurredAt。
// 早期版本数据库/导入数据可能缺少 created 事件：用 m_snapshot 补齐，
// 但以实体 id 去重，与事件绝不重复计数。
UsageStatistics TaskStore::usageStatistics(QString *error)
{
    if (!ensureLoaded()) {
        if (error) *error = m_lastError;
        return UsageStatistics();
    }
    QString failure;
    const QVector<EntityEvent> allEvents = m_repository.allEvents(&failure);
    if (!failure.isEmpty()) { fail(failure, error); return UsageStatistics(); }

    // 去重只发生在本函数内部；返回的 UsageStatistics 不携带任何 id。
    QSet<QString> createdTaskIds, createdNoteIds, completedTaskIds;
    QDateTime firstTaskAt;
    for (const EntityEvent &event : allEvents) {
        if (event.entityId.isEmpty()) continue;
        if (event.type == QStringLiteral("created")) {
            if (event.entityKind == EntityKind::Note) {
                createdNoteIds.insert(event.entityId);
            } else {
                createdTaskIds.insert(event.entityId);
                if (event.occurredAt.isValid()
                    && (!firstTaskAt.isValid() || event.occurredAt < firstTaskAt))
                    firstTaskAt = event.occurredAt;
            }
        } else if (event.entityKind == EntityKind::Task
                   && event.type == QStringLiteral("changed")
                   && event.field == QStringLiteral("status")
                   && event.newValue.type() == QVariant::String
                   && event.newValue.toString() == QStringLiteral("completed")
                   && !(event.oldValue.type() == QVariant::String
                        && event.oldValue.toString() == QStringLiteral("completed"))) {
            completedTaskIds.insert(event.entityId);
        }
    }
    for (const StoredEntity &stored : m_snapshot.entities) {
        const Entity &entity = stored.entity;
        if (entity.kind == EntityKind::Note) {
            if (!createdNoteIds.contains(entity.id)) createdNoteIds.insert(entity.id);
        } else if (!createdTaskIds.contains(entity.id)) {
            createdTaskIds.insert(entity.id);
            if (entity.createdAt.isValid()
                && (!firstTaskAt.isValid() || entity.createdAt < firstTaskAt))
                firstTaskAt = entity.createdAt;
        }
        // 事件缺失时代完成的早期任务：当前仍是完成态则补计一次（有事件则已在集合中）。
        if (entity.kind == EntityKind::Task && entity.completed)
            completedTaskIds.insert(entity.id);
    }
    UsageStatistics stats;
    stats.tasksCreated = createdTaskIds.size();
    stats.notesCreated = createdNoteIds.size();
    stats.tasksCompleted = completedTaskIds.size();
    stats.firstTaskAt = firstTaskAt;
    m_lastError.clear();
    if (error) error->clear();
    return stats;
}
QString TaskStore::beginEditSession(const QString &entityId)
{
    if (!ensureLoaded()) return QString();
    const StoredEntity *stored = find(entityId);
    if (!stored) { fail(QStringLiteral("实体不存在")); return QString(); }
    const QString sessionId = m_journal.beginEditSession(stored->entity);
    if (sessionId.isEmpty()) fail(QStringLiteral("无法创建编辑会话"));
    else m_lastError.clear();
    return sessionId;
}
bool TaskStore::endEditSession(const QString &sessionId)
{
    if (!ensureLoaded()) return false;
    const QString entityId = m_journal.entityId(sessionId);
    if (entityId.isEmpty()) { m_lastError.clear(); return true; }
    EntityChanges changes;
    changes.eventSaves = m_journal.eventsForEnd(sessionId, entity(entityId));
    if (changes.eventSaves.isEmpty()) {
        m_journal.finishEditSession(sessionId); m_lastError.clear(); return true;
    }
    // 提交失败时保留基线，调用方可以用同一 session UUID 重试。
    if (!commit(&changes)) return false;
    m_journal.finishEditSession(sessionId); m_lastError.clear(); return true;
}
bool TaskStore::endAllSessions()
{
    if (!ensureLoaded()) return false;
    QStringList sessions = m_journal.activeEditSessions(); sessions.sort();
    for (const QString &sessionId : sessions) if (!endEditSession(sessionId)) return false;
    m_lastError.clear(); return true;
}

QVector<ViewDef> TaskStore::viewDefs() const { return m_snapshot.viewDefs; }
ViewDef TaskStore::viewDef(const QString &id) const
{
    for (const ViewDef &row : m_snapshot.viewDefs) if (row.id == id) return row;
    return ViewDef();
}
QString TaskStore::createViewDef(const QString &name, const QString &specJson)
{
    if (!ensureLoaded()) return QString();
    const QString trimmed = name.trimmed();
    if (!validFilterName(trimmed)) {
        fail(QStringLiteral("过滤器名称必须为 1..64 个单行字符"));
        return QString();
    }
    QString normalized, failure;
    if (!filterspec::normalizeJson(specJson, &normalized, &failure)) {
        fail(failure.isEmpty() ? QStringLiteral("过滤器定义无效") : failure);
        return QString();
    }
    int nextOrder = 0;
    for (const ViewDef &row : m_snapshot.viewDefs) nextOrder = qMax(nextOrder, row.sortOrder + 1);
    const QDateTime now = utcNow();
    ViewDef row;
    row.id = newUuid(); row.name = trimmed; row.specJson = normalized; row.sortOrder = nextOrder;
    row.createdAt = now; row.updatedAt = now; row.revision = 1; row.serverRevision = 0;
    EntityChanges changes; changes.viewDefSaves.append(row);
    if (!commit(&changes)) return QString();
    m_lastError.clear();
    return row.id;
}
QString TaskStore::createViewDef(const QString &name, const QJsonObject &spec)
{
    const QString specJson = QString::fromUtf8(QJsonDocument(spec).toJson(QJsonDocument::Compact));
    return createViewDef(name, specJson);
}
bool TaskStore::saveViewDef(const ViewDef &viewDef)
{
    if (!ensureLoaded()) return false;
    const ViewDef *existing = nullptr;
    for (const ViewDef &row : m_snapshot.viewDefs) if (row.id == viewDef.id) existing = &row;
    if (!existing) return fail(QStringLiteral("过滤器不存在"));
    QString ignoredNormalized, existingFailure;
    if (!filterspec::normalizeJson(existing->specJson, &ignoredNormalized, &existingFailure))
        return fail(QStringLiteral("只能修改合法的过滤器"));
    if (viewDef.revision != existing->revision)
        return fail(QStringLiteral("过滤器已被其他操作修改，请重新加载"));
    ViewDef row = *existing;
    row.name = viewDef.name.trimmed();
    if (!validFilterName(row.name))
        return fail(QStringLiteral("过滤器名称必须为 1..64 个单行字符"));
    QString normalized, failure;
    if (!filterspec::normalizeJson(viewDef.specJson, &normalized, &failure))
        return fail(failure.isEmpty() ? QStringLiteral("过滤器定义无效") : failure);
    row.specJson = normalized;
    // 更新只改名称/条件，排序由创建时的连续追加顺序决定，不因草稿未带 sortOrder 而被打乱。
    if (viewDef.sortOrder < 0) return fail(QStringLiteral("过滤器排序非法"));
    if (row.name == existing->name && row.specJson == existing->specJson) {
        m_lastError.clear(); return true;
    }
    row.updatedAt = utcNow();
    EntityChanges changes; changes.viewDefSaves.append(row);
    return commit(&changes);
}
bool TaskStore::deleteViewDef(const QString &id)
{
    if (!ensureLoaded()) return false;
    const ViewDef *existing = nullptr;
    for (const ViewDef &row : m_snapshot.viewDefs) if (row.id == id) existing = &row;
    if (!existing) return fail(QStringLiteral("过滤器不存在"));
    QString normalized, failure;
    if (!filterspec::normalizeJson(existing->specJson, &normalized, &failure))
        return fail(QStringLiteral("只能删除合法的过滤器"));
    EntityChanges changes; changes.viewDefRemovals.append(id);
    return commit(&changes, true);
}

bool TaskStore::setLocalMeta(const QString &key, const QString &value)
{
    if (!ensureLoaded()) return false;
    if ((key == QStringLiteral("installation_id") || key == QStringLiteral("device_id")
         || key == QStringLiteral("inbox_list_id")) && value != localMeta(key))
        return fail(QStringLiteral("安装/设备 id 创建后不可通过通用接口修改"));
    if (key == QStringLiteral("signed_in") && value != QStringLiteral("0") && value != QStringLiteral("1"))
        return fail(QStringLiteral("signed_in 只能为 0 或 1"));
    if (key == QStringLiteral("default_timezone") && !entitycodec::validTimeZone(value)) return fail(QStringLiteral("默认 IANA 时区非法"));
    QString failure; if (!m_repository.setLocalMeta(key, value, &failure)) return fail(failure);
    return load();
}

bool TaskStore::exportBackup(const QString &path)
{
    if (!ensureLoaded()) return false;
    QString failure;
    const QVector<EntityEvent> events = m_repository.allEvents(&failure);
    if (!failure.isEmpty()) return fail(QStringLiteral("读取活动日志失败: ") + failure);
    const QByteArray metadata = QJsonDocument(backupcodec::toJson(m_snapshot, events)).toJson(QJsonDocument::Compact);
    qint64 attachmentBytes = 0;
    for (const Attachment &row : m_snapshot.attachments) attachmentBytes += row.size;
    if (!attachmentcodec::validateBackupSizes(metadata.size(), attachmentBytes, m_snapshot.attachments.size(), nullptr, &failure))
        return fail(failure);
    QSaveFile output(path); output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly)) return fail(QStringLiteral("创建备份失败: ") + output.errorString());
    const auto cancel = [this, &output](const QString &message) { output.cancelWriting(); return fail(message); };
    if (!m_attachmentStore) return cancel(QStringLiteral("附件目录未配置"));
    if (!attachmentcodec::writeBackupHeader(&output, metadata, static_cast<quint32>(m_snapshot.attachments.size()), &failure))
        return cancel(failure);
    for (const Attachment &row : m_snapshot.attachments) {
        QFile source(m_attachmentStore->filePath(row));
        if (!source.open(QIODevice::ReadOnly)) return cancel(QStringLiteral("导出附件失败: ") + source.errorString());
        if (source.size() != row.size || row.size <= 0 || row.size > attachmentcodec::kMaximumAttachmentBytes)
            return cancel(QStringLiteral("导出附件与元数据大小不一致: ") + row.relativePath);
        if (!attachmentcodec::writeBackupFrameHeader(&output, row.id, row.size, &failure)) return cancel(failure);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!attachmentcodec::copyBytes(&source, &output, row.size, &hash, &failure)) return cancel(failure);
        if (QString::fromLatin1(hash.result().toHex()) != row.sha256)
            return cancel(QStringLiteral("导出附件 SHA256 校验失败: ") + row.relativePath);
    }
    if (!output.commit()) return fail(QStringLiteral("提交备份失败: ") + output.errorString());
    m_lastError.clear(); return true;
}

bool TaskStore::importBackup(const QString &path)
{
    if (!ensureLoaded() || !endAllSessions()) return false;
    const QDateTime importedAt = utcNow(); // 整次导入共用一个事务时刻，解析与文件交换不改变到期边界。
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return fail(QStringLiteral("打开备份失败: ") + input.errorString());
    QByteArray metadataBytes; QVector<attachmentcodec::BackupFrameInfo> frames; QString failure;
    // 旧 JSON/KNBK、截断、重复帧、尾随数据均在动库前拒绝；附件内容不进入内存。
    if (!attachmentcodec::readBackupContainer(&input, &metadataBytes, &frames, &failure)) return fail(failure);
    QJsonParseError parseError; const QJsonDocument document = QJsonDocument::fromJson(metadataBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return fail(QStringLiteral("备份元数据 JSON 无效"));
    EntitySnapshot incoming; QVector<EntityEvent> incomingEvents; QString importedDefaultTimezone;
    if (!backupcodec::fromJson(document.object(), &incoming, &incomingEvents, &importedDefaultTimezone, &failure)) return fail(failure);
    if (frames.size() != incoming.attachments.size()) return fail(QStringLiteral("附件内容帧与元数据数量不一致"));
    QHash<QString, attachmentcodec::BackupFrameInfo> frameById;
    for (const attachmentcodec::BackupFrameInfo &frame : frames) frameById.insert(frame.id, frame);
    if (!m_attachmentStore) return fail(QStringLiteral("附件目录未配置"));
    RestoreFiles restore(dataDirPath(), m_attachmentStore->rootPath());
    if (!restore.create(&failure)) return fail(failure);
    const auto abortStaging = [this, &restore](const QString &message) {
        QString ignored; restore.rollback(&ignored); return fail(message);
    };
    for (const Attachment &row : incoming.attachments) {
        const auto frame = frameById.constFind(row.id);
        if (frame == frameById.constEnd()) return abortStaging(QStringLiteral("附件内容帧缺失或重复"));
        if (frame->size != row.size) return abortStaging(QStringLiteral("附件帧与元数据大小不一致"));
        QString stagedFailure;
        {
            QSaveFile staged(restore.stagingPath(row)); staged.setDirectWriteFallback(false);
            if (!staged.open(QIODevice::WriteOnly)) stagedFailure = QStringLiteral("创建附件暂存文件失败: ") + staged.errorString();
            else if (!input.seek(frame->offset)) { staged.cancelWriting(); stagedFailure = QStringLiteral("无法定位附件内容帧"); }
            else {
                QCryptographicHash hash(QCryptographicHash::Sha256);
                if (!attachmentcodec::copyBytes(&input, &staged, frame->size, &hash, &failure)) {
                    staged.cancelWriting(); stagedFailure = failure;
                } else if (QString::fromLatin1(hash.result().toHex()) != row.sha256) {
                    staged.cancelWriting(); stagedFailure = QStringLiteral("附件 SHA256 校验失败: ") + row.id;
                } else if (!staged.commit()) stagedFailure = QStringLiteral("提交附件暂存文件失败: ") + staged.errorString();
            }
        } // 先释放 QSaveFile 句柄，再在 Windows 上删除暂存目录。
        if (!stagedFailure.isEmpty()) return abortStaging(stagedFailure);
    }
    input.close();
    EntitySnapshot replaced;
    const bool ok = m_repository.replaceAll(incoming, incomingEvents, importedDefaultTimezone, importedAt, &replaced, &failure,
        [&restore](QString *error) { return restore.swap(error); });
    if (!ok) {
        QString rollbackError; restore.rollback(&rollbackError);
        if (!rollbackError.isEmpty()) failure += QStringLiteral("；") + rollbackError;
        return fail(failure);
    }
    m_snapshot = replaced; ++m_snapshotVersion;
    if (!restore.cleanup(&failure)) emit errorOccurred(failure);
    m_lastError.clear(); emit groupsChanged(); emit tasksReset(); return true;
}

} // namespace kl
