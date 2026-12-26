#include "WebTaskApi.h"

#include "TaskStore.h"
#include "../domain/EntityCodec.h"
#include "../domain/ViewSpec.h"

#include <QJsonArray>
#include <QThread>
#include <utility>

namespace kl {
namespace {

QJsonObject failure(int *status, int code, const QString &message)
{
    if (status) *status = code;
    return {{QStringLiteral("error"), message}};
}

QJsonObject storeFailure(const TaskStore &store, int *status)
{
    // 保留仓库二次 CAS 的冲突语义，不向页面透传 SQL、路径等底层错误信息。
    const QString message = store.lastError();
    if (message.endsWith(QStringLiteral("已被其他操作修改，请重新加载"))
        || message.startsWith(QStringLiteral("下一重复实例")))
        return failure(status, 409, message);
    return failure(status, 500, QStringLiteral("保存失败，请保留当前编辑内容并重试。"));
}

QJsonObject checkRevision(const QJsonObject &body, qint64 current, int *status)
{
    // 不经 JSON double，避免大于 2^53 的相邻版本在浏览器里变得相等。
    const QString text = body.value(QStringLiteral("revision")).toString();
    bool ok = false;
    const qint64 expected = text.toLongLong(&ok);
    if (!ok || expected < 1 || text != QString::number(expected))
        return failure(status, 400, QStringLiteral("请提供十进制字符串格式的版本号。"));
    if (expected != current)
        return failure(status, 409, QStringLiteral("内容已被修改，请保留草稿并重新加载。"));
    return {};
}

bool onlyFields(const QJsonObject &body, const QStringList &fields)
{
    for (auto it = body.constBegin(); it != body.constEnd(); ++it)
        if (!fields.contains(it.key())) return false;
    return true;
}

bool validName(const QString &text, int maxLength)
{
    return !text.isEmpty() && text.size() <= maxLength && !text.contains(QChar::Null)
        && !text.contains(QLatin1Char('\n')) && !text.contains(QLatin1Char('\r'));
}

TaskList findList(const TaskStore &store, const QString &id)
{
    for (const TaskList &list : store.lists())
        if (list.id == id) return list;
    return {};
}

QJsonObject listJson(const TaskList &list)
{
    return {{QStringLiteral("id"), list.id}, {QStringLiteral("name"), list.name},
            {QStringLiteral("revision"), QString::number(list.revision)},
            {QStringLiteral("kind"), entityKindName(list.kind)},
            {QStringLiteral("archived"), list.archivedAtUtcMs > 0}};
}

bool activeTask(const TaskStore &store, const Entity &task)
{
    return task.kind == EntityKind::Task && task.status == TaskStatus::Active
        && !task.deleted && !store.isListArchived(task.listId);
}

QJsonObject taskJson(const TaskStore &store, const Entity &task, qint64 revision)
{
    // 空 DesktopNote 的 open 默认是 true，必须同时检查本机是否真的存在该行。
    const DesktopNote note = store.desktopNote(task.id);
    QJsonArray reminders;
    for (const TaskReminder &row : task.reminders) {
        reminders.append(QJsonObject{{QStringLiteral("id"), row.id},
                                     {QStringLiteral("triggerAtUtcMs"), entitycodec::dateJson(row.triggerAt)},
                                     {QStringLiteral("delivered"), row.deliveredAt.isValid()}});
    }
    QJsonArray checklist;
    for (const ChecklistItem &item : task.checklist) {
        checklist.append(QJsonObject{{QStringLiteral("id"), item.id},
                                     {QStringLiteral("text"), item.text},
                                     {QStringLiteral("done"), item.done}});
    }
    return {{QStringLiteral("id"), task.id}, {QStringLiteral("title"), task.title},
            {QStringLiteral("reminders"), reminders}, {QStringLiteral("checklist"), checklist},
            {QStringLiteral("body"), task.body}, {QStringLiteral("completed"), task.completed},
            {QStringLiteral("abandoned"), task.status == TaskStatus::Abandoned},
            {QStringLiteral("revision"), QString::number(revision)},
            {QStringLiteral("listId"), task.listId},
            {QStringLiteral("desktopOpen"), !note.id.isEmpty() && note.open && activeTask(store, task)},
            {QStringLiteral("starred"), task.pinnedAt.isValid()},
            {QStringLiteral("kind"), entityKindName(task.kind)},
            {QStringLiteral("status"), taskStatusName(task.status)},
            {QStringLiteral("deleted"), task.deleted},
            {QStringLiteral("parentId"), task.parentId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(task.parentId)},
            {QStringLiteral("priority"), task.priority},
            {QStringLiteral("allDayDate"), entitycodec::allDayJson(task.allDayDate)},
            {QStringLiteral("effectiveDate"), entitycodec::allDayJson(effectiveDate(task))},
            {QStringLiteral("startAtUtcMs"), entitycodec::dateJson(task.startAt)},
            {QStringLiteral("dueAtUtcMs"), entitycodec::dateJson(task.dueAt)},
            {QStringLiteral("createdAtUtcMs"), entitycodec::dateJson(task.createdAt)},
            {QStringLiteral("updatedAtUtcMs"), entitycodec::dateJson(task.updatedAt)},
            {QStringLiteral("completedAtUtcMs"), entitycodec::dateJson(task.completedAt)},
            {QStringLiteral("tags"), QJsonArray::fromStringList(task.tags)},
            {QStringLiteral("recurrence"), task.recurrence}};
}

QJsonObject taskResult(const TaskStore &store, const QString &id)
{
    // 便签关窗可能同步保存正文，不能把写入前的草稿当作结果返回。
    return {{QStringLiteral("task"), taskJson(store, store.entity(id), store.entityRevisions().value(id))}};
}

QJsonObject snapshot(const TaskStore &store)
{
    const auto revisions = store.entityRevisions();
    QJsonArray tasks, lists;
    for (const Entity &task : store.entities()) tasks.append(taskJson(store, task, revisions.value(task.id)));
    for (const TaskList &list : store.lists()) lists.append(listJson(list));
    return {{QStringLiteral("tasks"), tasks}, {QStringLiteral("lists"), lists},
            {QStringLiteral("inboxId"), store.inboxListId()}};
}

QJsonObject createTask(TaskStore &store, const QJsonObject &body, int *status)
{
    const QString title = body.value(QStringLiteral("title")).toString().trimmed();
    if (!validName(title, 500))
        return failure(status, 400, QStringLiteral("请输入 1 到 500 个字符的单行标题。"));
    QString id;
    if (body.contains(QStringLiteral("parentId"))) {
        if (!onlyFields(body, {QStringLiteral("title"), QStringLiteral("parentId")}))
            return failure(status, 400, QStringLiteral("子任务的清单和日期由父任务决定。"));
        const QString parentId = body.value(QStringLiteral("parentId")).toString();
        if (!isUuid(parentId)) return failure(status, 400, QStringLiteral("父任务编号无效。"));
        const Entity parent = store.entity(parentId);
        if (parent.id.isEmpty()) return failure(status, 404, QStringLiteral("父任务不存在。"));
        if (!activeTask(store, parent))
            return failure(status, 409, QStringLiteral("只能在未归档的进行中任务下添加子任务。"));
        id = store.createSubtask(title, parent.id);
    } else {
        if (!onlyFields(body, {QStringLiteral("title"), QStringLiteral("listId"), QStringLiteral("allDayDate")}))
            return failure(status, 400, QStringLiteral("新建任务包含不支持的字段。"));
        const QJsonValue listId = body.value(QStringLiteral("listId"));
        if (!listId.isUndefined() && !isUuid(listId.toString()))
            return failure(status, 400, QStringLiteral("清单编号无效。"));
        const TaskList list = findList(store, listId.toString(store.inboxListId()));
        if (list.id.isEmpty()) return failure(status, 404, QStringLiteral("清单不存在。"));
        if (list.archivedAtUtcMs > 0) return failure(status, 409, QStringLiteral("请先取消清单归档。"));
        QDate date;
        if (body.contains(QStringLiteral("allDayDate"))
            && (!entitycodec::readAllDay(body.value(QStringLiteral("allDayDate")), &date, nullptr)
                || (date.isValid() && list.kind == EntityKind::Note)))
            return failure(status, 400, QStringLiteral("只能为任务指定有效的全天日期。"));
        id = list.kind == EntityKind::Note ? store.createNote(title, list.id)
                                           : store.createTask(title, list.id, QString(), QString(), date);
    }
    if (id.isEmpty()) return storeFailure(store, status);
    if (status) *status = 201;
    return taskResult(store, id);
}

QString applySchedule(const QJsonObject &body, Entity *draft)
{
    const QJsonValue day = body.value(QStringLiteral("allDayDate"));
    const QJsonValue start = body.value(QStringLiteral("startAtUtcMs"));
    const QJsonValue due = body.value(QStringLiteral("dueAtUtcMs"));
    const QJsonValue recurrence = body.value(QStringLiteral("recurrence"));
    if (day.isUndefined() && start.isUndefined() && due.isUndefined() && recurrence.isUndefined()) return {};
    if (draft->kind != EntityKind::Task) return QStringLiteral("笔记不支持任务日期和重复规则。");
    if ((!day.isUndefined() && !entitycodec::readAllDay(day, &draft->allDayDate, nullptr))
        || (!start.isUndefined() && !entitycodec::readDate(start, &draft->startAt, nullptr))
        || (!due.isUndefined() && !entitycodec::readDate(due, &draft->dueAt, nullptr)))
        return QStringLiteral("请使用有效的全天日期、UTC 毫秒时间或 null。");
    const bool timed = draft->startAt.isValid() || draft->dueAt.isValid();
    if (draft->allDayDate.isValid() && timed) return QStringLiteral("全天日期与具体时刻不能同时设置，请显式清空另一项。");
    if (draft->startAt.isValid() && draft->dueAt.isValid() && draft->startAt > draft->dueAt)
        return QStringLiteral("开始时间不能晚于截止时间。");
    if (!recurrence.isUndefined()) {
        draft->recurrence = recurrence.toString().trimmed();
        if (draft->recurrence.isEmpty() || !isValidRecurrence(draft->recurrence))
            return QStringLiteral("重复规则无效。");
    }
    if (!draft->allDayDate.isValid() && !timed && draft->recurrence != QStringLiteral("none"))
        return QStringLiteral("重复任务必须指定日期或时间。");
    return {};
}

QString applyEdits(const QJsonObject &body, Entity *draft)
{
    if (body.size() < 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("title"),
            QStringLiteral("body"), QStringLiteral("starred"), QStringLiteral("priority"),
            QStringLiteral("tags"), QStringLiteral("allDayDate"), QStringLiteral("startAtUtcMs"),
            QStringLiteral("dueAtUtcMs"), QStringLiteral("recurrence")}))
        return QStringLiteral("缺少修改内容或包含不支持的字段。");
    if (body.contains(QStringLiteral("title"))) {
        draft->title = body.value(QStringLiteral("title")).toString().trimmed();
        if (!validName(draft->title, 500)) return QStringLiteral("请输入 1 到 500 个字符的单行标题。");
    }
    const auto text = body.value(QStringLiteral("body"));
    if (!text.isUndefined()) {
        if (!text.isString()) return QStringLiteral("正文必须为字符串。");
        draft->body = text.toString();
    }
    const auto starred = body.value(QStringLiteral("starred"));
    if (!starred.isUndefined()) {
        if (!starred.isBool()) return QStringLiteral("置顶状态必须为布尔值。");
        if (starred.toBool() != draft->pinnedAt.isValid())
            draft->pinnedAt = starred.toBool() ? utcNow() : QDateTime();
    }
    const auto tags = body.value(QStringLiteral("tags"));
    if (!tags.isUndefined()) {
        if (!tags.isArray()) return QStringLiteral("标签必须为字符串数组。");
        draft->tags.clear();
        for (const QJsonValue &tag : tags.toArray()) {
            const QString name = tag.toString().trimmed();
            if (name.isEmpty()) return QStringLiteral("标签必须为非空字符串。");
            draft->tags.append(name);
        }
    }
    const auto priority = body.value(QStringLiteral("priority"));
    if (!priority.isUndefined()) {
        qint64 number = 0;
        if (!entitycodec::readInteger(priority, 0, 3, &number)) return QStringLiteral("优先级必须为 0 到 3 的整数。");
        draft->priority = static_cast<int>(number);
    }
    return applySchedule(body, draft);
}

QJsonObject patchTask(TaskStore &store, Entity task, const QJsonObject &body, int *status)
{
    const auto error = checkRevision(body, store.entityRevisions().value(task.id), status);
    if (!error.isEmpty()) return error;
    if (!task.deleted && store.isListArchived(task.listId))
        return failure(status, 409, QStringLiteral("请先取消清单归档。"));
    // 完成、放弃和回收各是独立的业务命令，不能拆成两次提交而出现部分成功。
    bool saved;
    if (body.contains(QStringLiteral("deleted"))) {
        const auto deleted = body.value(QStringLiteral("deleted"));
        if (body.size() != 2 || !deleted.isBool())
            return failure(status, 400, QStringLiteral("请单独提交布尔值形式的回收站状态。"));
        saved = deleted.toBool() ? store.trashTask(task.id) : store.restoreTask(task.id);
    } else if (task.deleted) {
        return failure(status, 409, QStringLiteral("请先恢复任务。"));
    } else if (body.contains(QStringLiteral("completed"))) {
        const auto completed = body.value(QStringLiteral("completed"));
        if (body.size() != 2 || !completed.isBool() || task.kind != EntityKind::Task)
            return failure(status, 400, QStringLiteral("请单独提交布尔值形式的任务完成状态。"));
        saved = store.setCompleted(task.id, completed.toBool());
    } else if (body.contains(QStringLiteral("abandoned"))) {
        const auto abandoned = body.value(QStringLiteral("abandoned"));
        if (body.size() != 2 || !abandoned.isBool() || task.kind != EntityKind::Task)
            return failure(status, 400, QStringLiteral("请单独提交布尔值形式的任务放弃状态。"));
        // 不能借“恢复放弃”撤销完成，尤其不能误删已经生成的下一重复实例。
        if (task.status == TaskStatus::Completed)
            return failure(status, 409, QStringLiteral("请先撤销完成，再更改放弃状态。"));
        saved = abandoned.toBool() ? store.abandonTask(task.id) : store.setStatus(task.id, TaskStatus::Active);
    } else {
        const QString message = applyEdits(body, &task);
        if (!message.isEmpty()) return failure(status, 400, message);
        saved = store.saveTask(task);
    }
    if (!saved) return storeFailure(store, status);
    return taskResult(store, task.id);
}

// Store 中检查项和提醒的修改命令只接收子项 ID，必须先核对它属于路径中的实体。
template<typename Item>
bool ownsItem(const QVector<Item> &items, const QString &entityId, const QString &id)
{
    for (const Item &item : items)
        if (item.id == id && item.entityId == entityId) return true;
    return false;
}

QJsonObject changeChecklist(TaskStore &store, const Entity &task, const QString &itemId,
                            const QByteArray &method, const QJsonObject &body, int *status)
{
    const auto error = checkRevision(body, store.entityRevisions().value(task.id), status);
    if (!error.isEmpty()) return error;
    // 和原生详情编辑器一样，检查项是任务与笔记共用的内容，并非只属于进行中的任务。
    if (task.deleted || store.isListArchived(task.listId))
        return failure(status, 409, QStringLiteral("请先恢复内容或取消清单归档，再修改检查项。"));
    if (method == "POST") {
        const QString text = body.value(QStringLiteral("text")).toString().trimmed();
        if (body.size() != 2 || !validName(text, 32767)) // 与原生 QLineEdit 默认长度一致
            return failure(status, 400, QStringLiteral("请输入非空的单行检查项。"));
        if (store.addChecklistItem(task.id, text).isEmpty()) return storeFailure(store, status);
        if (status) *status = 201;
    } else {
        if (!ownsItem(task.checklist, task.id, itemId))
            return failure(status, 404, QStringLiteral("找不到此检查项。"));
        if (method == "PATCH") {
            const auto done = body.value(QStringLiteral("done"));
            if (body.size() != 2 || !done.isBool())
                return failure(status, 400, QStringLiteral("请提交布尔值形式的检查项完成状态。"));
            if (!store.setChecklistDone(itemId, done.toBool())) return storeFailure(store, status);
        } else {
            if (body.size() != 1) return failure(status, 400, QStringLiteral("删除检查项仅接受版本号。"));
            if (!store.removeChecklistItem(itemId)) return storeFailure(store, status);
        }
    }
    return taskResult(store, task.id);
}

QJsonObject changeReminder(TaskStore &store, const Entity &task, const QString &reminderId,
                           const QJsonObject &body, int *status)
{
    if (!activeTask(store, task))
        return failure(status, 409, QStringLiteral("只能修改未归档的进行中任务的提醒。"));
    if (reminderId.isEmpty()) {
        QDateTime trigger;
        if (body.size() != 1 || !entitycodec::readDate(body.value(QStringLiteral("triggerAtUtcMs")), &trigger, nullptr)
            || !trigger.isValid())
            return failure(status, 400, QStringLiteral("请提供有效的 UTC 毫秒提醒时间。"));
        if (store.addReminder(task.id, trigger).id.isEmpty()) return storeFailure(store, status);
        if (status) *status = 201;
    } else {
        if (!body.isEmpty()) return failure(status, 400, QStringLiteral("删除提醒不接受额外参数。"));
        if (!ownsItem(task.reminders, task.id, reminderId))
            return failure(status, 404, QStringLiteral("该任务没有此提醒。"));
        if (!store.removeReminder(reminderId)) return storeFailure(store, status);
    }
    return taskResult(store, task.id);
}

QJsonObject saveList(TaskStore &store, QString id, const QJsonObject &body, int *status)
{
    const QString name = body.value(QStringLiteral("name")).toString().trimmed();
    if (id.isEmpty()) {
        const QString kind = body.contains(QStringLiteral("kind"))
            ? body.value(QStringLiteral("kind")).toString() : QStringLiteral("task");
        if (!onlyFields(body, {QStringLiteral("name"), QStringLiteral("kind")})
            || !validName(name, kListNameMaxLength)
            || (kind != QStringLiteral("task") && kind != QStringLiteral("note")))
            return failure(status, 400, QStringLiteral("清单名称或类型不正确。"));
        id = store.createList(name, QString(), entityKindFromName(kind));
        if (id.isEmpty()) return storeFailure(store, status);
        if (status) *status = 201;
    } else {
        TaskList list = findList(store, id);
        if (list.id.isEmpty()) return failure(status, 404, QStringLiteral("清单不存在。"));
        const auto error = checkRevision(body, list.revision, status);
        if (!error.isEmpty()) return error;
        if (list.inbox || body.size() != 2)
            return failure(status, 400, QStringLiteral("只能为普通清单单独修改名称或归档状态。"));
        if (body.value(QStringLiteral("archived")).isBool()) {
            if (!store.setListArchived(id, body.value(QStringLiteral("archived")).toBool()))
                return storeFailure(store, status);
        } else if (validName(name, kListNameMaxLength)) {
            list.name = name;
            if (!store.saveList(list)) return storeFailure(store, status);
        } else return failure(status, 400, QStringLiteral("清单名称或归档状态无效。"));
    }
    return {{QStringLiteral("list"), listJson(findList(store, id))}};
}

} // namespace

WebTaskApi::WebTaskApi(TaskStore *store, QObject *parent) : QObject(parent), m_store(store)
{
    if (store) {
        connect(store, &TaskStore::taskChanged, this, &WebTaskApi::snapshotChanged);
        connect(store, &TaskStore::tasksReset, this, &WebTaskApi::snapshotChanged);
    }
}

void WebTaskApi::setDesktopHandler(std::function<bool(const QString &, bool)> handler)
{
    m_desktopHandler = std::move(handler);
}

QJsonObject WebTaskApi::handle(const QByteArray &method, const QString &path, const QJsonObject &body, int *status)
{
    if (status) *status = 200;
    if (QThread::currentThread() != thread() || !m_store || m_store->thread() != thread()
        || m_store->inboxListId().isEmpty())
        return failure(status, 503, QStringLiteral("任务服务暂不可用。"));

    const auto notFound = [status] { return failure(status, 404, QStringLiteral("接口不存在。")); };
    const auto wrongMethod = [status] { return failure(status, 405, QStringLiteral("不支持此请求方法。")); };
    const QString prefix = QStringLiteral("/api/v1/");
    if (!path.startsWith(prefix)) return notFound();
    const QStringList parts = path.mid(prefix.size()).split(QLatin1Char('/'));
    if (parts.size() > 1 && !isUuid(parts.at(1))) return notFound();
    if (parts.first() == QStringLiteral("lists")) {
        if (parts.size() > 2) return notFound();
        if ((parts.size() == 1 && method != "POST") || (parts.size() == 2 && method != "PATCH"))
            return wrongMethod();
        return saveList(*m_store, parts.value(1), body, status);
    }
    if (parts.first() != QStringLiteral("tasks")) return notFound();
    if (parts.size() == 1) {
        if (method == "GET") return snapshot(*m_store);
        if (method == "POST") return createTask(*m_store, body, status);
        return wrongMethod();
    }
    const Entity task = m_store->entity(parts.at(1));
    if (task.id.isEmpty()) return failure(status, 404, QStringLiteral("任务不存在。"));
    if (parts.size() == 2) {
        if (method != "PATCH") return wrongMethod();
        return patchTask(*m_store, task, body, status);
    }
    const bool checklist = parts.at(2) == QStringLiteral("checklist");
    if (checklist || parts.at(2) == QStringLiteral("reminders")) {
        if (parts.size() > 4 || (parts.size() == 4 && !isUuid(parts.at(3)))) return notFound();
        if (parts.size() == 3) {
            if (method != "POST") return wrongMethod();
        } else if (method != "DELETE" && !(checklist && method == "PATCH")) return wrongMethod();
        if (checklist) return changeChecklist(*m_store, task, parts.value(3), method, body, status);
        return changeReminder(*m_store, task, parts.value(3), body, status);
    }
    if (parts.size() != 3 || parts.last() != QStringLiteral("desktop-note")) return notFound();
    if (method != "PUT") return wrongMethod();
    const auto open = body.value(QStringLiteral("open"));
    if (body.size() != 1 || !open.isBool()) return failure(status, 400, QStringLiteral("请指定是否打开桌面便签。"));
    if (open.toBool() && !activeTask(*m_store, task))
        return failure(status, 409, QStringLiteral("只有未归档的进行中任务能贴到桌面。"));
    if (!m_desktopHandler) return failure(status, 503, QStringLiteral("桌面便签服务暂不可用。"));
    if (!m_desktopHandler(task.id, open.toBool()))
        return failure(status, 500, QStringLiteral("桌面便签状态保存失败，请重试。"));
    return taskResult(*m_store, task.id);
}

} // namespace kl
