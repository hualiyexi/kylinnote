#include <functional>
#include "WebTaskApi.h"

#include "AttachmentStore.h"
#include "TaskStore.h"
#include "TextStatistics.h"
#include "../domain/EntityCodec.h"
#include "../domain/FilterSpec.h"
#include "../domain/ViewSpec.h"
#include "../localweb/LocalWebServer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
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
    if (message.contains(QStringLiteral("节假日")))
        return failure(status, 400, message);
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

bool decodeCanonicalBase64(const QByteArray &encoded, QByteArray *out)
{
    if (encoded.isEmpty() || encoded.size() > 4096 || encoded.size() % 4 != 0) return false;
    const QByteArray decoded = QByteArray::fromBase64(encoded);
    if (decoded.isEmpty() || decoded.toBase64() != encoded) return false;
    *out = decoded;
    return true;
}

bool decodeStrictUtf8(const QByteArray &bytes, QString *out)
{
    if (bytes.isEmpty()) return false;
    QString result;
    result.reserve(bytes.size());
    const unsigned char *data = reinterpret_cast<const unsigned char *>(bytes.constData());
    const int size = bytes.size();
    int index = 0;
    while (index < size) {
        const unsigned char first = data[index++];
        if (first < 0x80) {
            if (first == 0) return false;
            result.append(QChar(first));
            continue;
        }
        int extra = 0;
        uint codePoint = 0;
        uint minimum = 0;
        if (first >= 0xC2 && first <= 0xDF) { extra = 1; codePoint = first & 0x1F; minimum = 0x80; }
        else if (first >= 0xE0 && first <= 0xEF) { extra = 2; codePoint = first & 0x0F; minimum = 0x800; }
        else if (first >= 0xF0 && first <= 0xF4) { extra = 3; codePoint = first & 0x07; minimum = 0x10000; }
        else return false;
        if (index + extra > size) return false;
        for (int i = 0; i < extra; ++i) {
            const unsigned char next = data[index++];
            if ((next & 0xC0) != 0x80) return false;
            codePoint = (codePoint << 6) | (next & 0x3F);
        }
        if (codePoint < minimum || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF))
            return false;
        if (codePoint <= 0xFFFF) {
            result.append(QChar(static_cast<ushort>(codePoint)));
        } else {
            const uint value = codePoint - 0x10000;
            result.append(QChar(static_cast<ushort>(0xD800 + (value >> 10))));
            result.append(QChar(static_cast<ushort>(0xDC00 + (value & 0x3FF))));
        }
    }
    *out = result;
    return true;
}

QJsonObject attachmentJson(const Attachment &attachment)
{
    return {{QStringLiteral("id"), attachment.id},
            {QStringLiteral("originalName"), attachment.originalName},
            {QStringLiteral("mime"), attachment.mime},
            {QStringLiteral("size"), static_cast<double>(attachment.size)},
            {QStringLiteral("isImage"), attachment.isImage},
            {QStringLiteral("localState"), attachmentFileStateName(attachment.localState)},
            {QStringLiteral("createdAtUtcMs"), entitycodec::dateJson(attachment.createdAt)},
            {QStringLiteral("sortOrder"), attachment.sortOrder}};
}

TaskList findList(const TaskStore &store, const QString &id)
{
    for (const TaskList &list : store.lists())
        if (list.id == id) return list;
    return {};
}

Folder findFolder(const TaskStore &store, const QString &id)
{
    for (const Folder &folder : store.folders())
        if (folder.id == id) return folder;
    return {};
}

Section findSection(const TaskStore &store, const QString &id)
{
    for (const Section &section : store.sections())
        if (section.id == id) return section;
    return {};
}

QJsonObject folderJson(const Folder &folder)
{
    return {{QStringLiteral("id"), folder.id}, {QStringLiteral("name"), folder.name},
            {QStringLiteral("revision"), QString::number(folder.revision)},
            {QStringLiteral("icon"), folder.icon}, {QStringLiteral("sortOrder"), folder.sortOrder}};
}

QJsonObject sectionJson(const Section &section)
{
    return {{QStringLiteral("id"), section.id}, {QStringLiteral("listId"), section.listId},
            {QStringLiteral("name"), section.name}, {QStringLiteral("revision"), QString::number(section.revision)},
            {QStringLiteral("sortOrder"), section.sortOrder}};
}

QJsonObject listJson(const TaskList &list)
{
    return {{QStringLiteral("id"), list.id}, {QStringLiteral("name"), list.name},
            {QStringLiteral("revision"), QString::number(list.revision)},
            {QStringLiteral("folderId"), list.folderId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(list.folderId)},
            {QStringLiteral("icon"), list.icon}, {QStringLiteral("color"), list.color},
            {QStringLiteral("sortOrder"), list.sortOrder},
            {QStringLiteral("archived"), list.archivedAtUtcMs > 0},
            {QStringLiteral("pinned"), list.pinned}};
}

bool normalizedFilterSpec(const ViewDef &row, QJsonObject *specOut)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(row.specJson.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return false;
    QJsonObject normalized;
    if (!filterspec::normalize(document.object(), &normalized, nullptr)) return false;
    if (specOut) *specOut = normalized;
    return true;
}

QJsonObject filterJson(const ViewDef &row, const QJsonObject &spec)
{
    return {{QStringLiteral("id"), row.id}, {QStringLiteral("name"), row.name},
            {QStringLiteral("revision"), QString::number(row.revision)},
            {QStringLiteral("sortOrder"), row.sortOrder}, {QStringLiteral("spec"), spec}};
}

bool findLegalFilter(const TaskStore &store, const QString &id, ViewDef *filterOut, QJsonObject *specOut)
{
    for (const ViewDef &row : store.viewDefs()) {
        if (row.id != id) continue;
        QJsonObject spec;
        if (!normalizedFilterSpec(row, &spec)) return false;
        if (filterOut) *filterOut = row;
        if (specOut) *specOut = spec;
        return true;
    }
    return false;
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
    // 转成笔记后，日期字段仍按实体保留值输出（月历“所有笔记”与有日期笔记过滤依赖它们）；
    // 提醒与重复继续暂停展示，continuousReminder/recurrence 对外隐藏，调度与状态资格不变。
    const bool suspended = task.kind == EntityKind::Note;
    const auto shownDate = [](const QDateTime &value) { return entitycodec::dateJson(value); };
    const auto shownDay = [](const QDate &value) { return entitycodec::allDayJson(value); };
    QJsonArray reminders;
    if (!suspended) for (const TaskReminder &row : task.reminders) {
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
    QJsonArray attachments;
    for (const Attachment &attachment : store.attachments(task.id))
        attachments.append(attachmentJson(attachment));
    return {{QStringLiteral("id"), task.id}, {QStringLiteral("title"), task.title},
            {QStringLiteral("reminders"), reminders}, {QStringLiteral("checklist"), checklist},
            {QStringLiteral("attachments"), attachments}, {QStringLiteral("body"), task.body}, {QStringLiteral("completed"), task.completed},
            {QStringLiteral("abandoned"), task.status == TaskStatus::Abandoned},
            {QStringLiteral("revision"), QString::number(revision)},
            {QStringLiteral("listId"), task.listId},
            {QStringLiteral("desktopOpen"), !note.id.isEmpty() && note.open && activeTask(store, task)},
            {QStringLiteral("starred"), task.pinnedAt.isValid()},
            {QStringLiteral("pinnedAtUtcMs"), shownDate(task.pinnedAt)},
            {QStringLiteral("pinnedOrder"), static_cast<double>(task.pinnedOrder)},
            {QStringLiteral("kind"), entityKindName(task.kind)},
            {QStringLiteral("status"), taskStatusName(task.status)},
            {QStringLiteral("deleted"), task.deleted},
            {QStringLiteral("parentId"), task.parentId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(task.parentId)},
            {QStringLiteral("sectionId"), task.sectionId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(task.sectionId)},
            {QStringLiteral("sortOrder"), task.sortOrder},
            {QStringLiteral("priority"), task.priority},
            {QStringLiteral("allDayDate"), shownDay(task.allDayDate)},
            {QStringLiteral("allDayEndDate"), shownDay(task.allDayEndDate)},
            {QStringLiteral("effectiveDate"), shownDay(effectiveDate(task))},
            {QStringLiteral("startAtUtcMs"), shownDate(task.startAt)},
            {QStringLiteral("dueAtUtcMs"), shownDate(task.dueAt)},
            {QStringLiteral("createdAtUtcMs"), entitycodec::dateJson(task.createdAt)},
            {QStringLiteral("updatedAtUtcMs"), entitycodec::dateJson(task.updatedAt)},
            {QStringLiteral("completedAtUtcMs"), entitycodec::dateJson(task.completedAt)},
            {QStringLiteral("tags"), QJsonArray::fromStringList(task.tags)},
            {QStringLiteral("recurrence"), suspended ? QStringLiteral("none") : task.recurrence},
            {QStringLiteral("recurrenceCycle"), suspended ? 0 : task.recurrenceCycle},
            {QStringLiteral("continuousReminder"), suspended ? false : task.continuousReminder}};
}

QJsonObject taskResult(const TaskStore &store, const QString &id)
{
    // 便签关窗可能同步保存正文，不能把写入前的草稿当作结果返回。
    return {{QStringLiteral("task"), taskJson(store, store.entity(id), store.entityRevisions().value(id))}};
}

QJsonObject snapshot(const TaskStore &store)
{
    const auto revisions = store.entityRevisions();
    QJsonArray tasks, lists, folders, sections, filters;
    for (const Entity &task : store.entities()) tasks.append(taskJson(store, task, revisions.value(task.id)));
    for (const TaskList &list : store.lists()) lists.append(listJson(list));
    for (const Folder &folder : store.folders()) folders.append(folderJson(folder));
    for (const Section &section : store.sections()) sections.append(sectionJson(section));
    for (const ViewDef &filter : store.viewDefs()) {
        QJsonObject spec;
        if (normalizedFilterSpec(filter, &spec)) filters.append(filterJson(filter, spec));
    }
    return {{QStringLiteral("tasks"), tasks}, {QStringLiteral("lists"), lists},
            {QStringLiteral("folders"), folders}, {QStringLiteral("sections"), sections},
            {QStringLiteral("filters"), filters}, {QStringLiteral("inboxId"), store.inboxListId()},
            {QStringLiteral("dropVersion"), store.dropVersion()}};
}

QString applySchedule(const QJsonObject &body, Entity *draft);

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
        if (!onlyFields(body, {QStringLiteral("title"), QStringLiteral("kind"), QStringLiteral("listId"), QStringLiteral("allDayDate"),
                QStringLiteral("allDayEndDate"), QStringLiteral("sectionId"), QStringLiteral("startAtUtcMs"), QStringLiteral("dueAtUtcMs"),
                QStringLiteral("recurrence"), QStringLiteral("reminderAtUtcMs"), QStringLiteral("reminders"),
                QStringLiteral("continuousReminder")}))
            return failure(status, 400, QStringLiteral("新建内容包含不支持的字段。"));
        const QString kind = body.contains(QStringLiteral("kind"))
            ? body.value(QStringLiteral("kind")).toString() : QStringLiteral("task");
        if ((body.contains(QStringLiteral("kind")) && !body.value(QStringLiteral("kind")).isString())
            || (kind != QStringLiteral("task") && kind != QStringLiteral("note")))
            return failure(status, 400, QStringLiteral("新建内容的类型无效。"));
        const QJsonValue listId = body.value(QStringLiteral("listId"));
        if (!listId.isUndefined() && !isUuid(listId.toString()))
            return failure(status, 400, QStringLiteral("清单编号无效。"));
        const TaskList list = findList(store, listId.toString(store.inboxListId()));
        if (list.id.isEmpty()) return failure(status, 404, QStringLiteral("清单不存在。"));
        if (list.archivedAtUtcMs > 0) return failure(status, 409, QStringLiteral("请先取消清单归档。"));
        const QString sectionId = body.value(QStringLiteral("sectionId")).toString();
        if (body.contains(QStringLiteral("sectionId"))
            && (!body.value(QStringLiteral("sectionId")).isString() || (!sectionId.isEmpty() && !isUuid(sectionId))))
            return failure(status, 400, QStringLiteral("分区编号无效。"));
        if (!sectionId.isEmpty()) {
            const Section section = findSection(store, sectionId);
            if (section.id.isEmpty() || section.listId != list.id)
                return failure(status, 404, QStringLiteral("分区不存在或不属于目标清单。"));
        }
        Entity schedule;
        schedule.kind = entityKindFromName(kind);
        const QString scheduleError = applySchedule(body, &schedule);
        if (!scheduleError.isEmpty()) return failure(status, 400, scheduleError);
        QDateTime reminderAt;
        if (body.contains(QStringLiteral("reminderAtUtcMs"))
            && (schedule.kind != EntityKind::Task
                || !entitycodec::readDate(body.value(QStringLiteral("reminderAtUtcMs")), &reminderAt, nullptr)
                || (!body.value(QStringLiteral("reminderAtUtcMs")).isNull() && !reminderAt.isValid())))
            return failure(status, 400, QStringLiteral("只能为任务指定有效的提醒时间。"));
        // 一次创建多条提醒：与单条字段互斥；全部校验通过后才交给 Store 在同一次提交里写入，
        // 任一元素非法整单拒绝。去重口径与逐条新增接口一致——不按触发时刻去重，每个元素各建一条；
        // 空数组表示没有提醒。与单条字段一样，笔记不允许出现这个键。
        bool continuousReminder = false;
        if (body.contains(QStringLiteral("continuousReminder"))) {
            if (!body.value(QStringLiteral("continuousReminder")).isBool())
                return failure(status, 400, QStringLiteral("持续提醒必须为布尔值。"));
            continuousReminder = body.value(QStringLiteral("continuousReminder")).toBool();
            if (schedule.kind != EntityKind::Task)
                return failure(status, 400, QStringLiteral("只能为任务指定持续提醒。"));
        }
        QVector<QDateTime> reminders;
        if (body.contains(QStringLiteral("reminders"))) {
            const QJsonValue rows = body.value(QStringLiteral("reminders"));
            if (body.contains(QStringLiteral("reminderAtUtcMs")))
                return failure(status, 400, QStringLiteral("单条提醒与提醒数组不能同时提交。"));
            if (schedule.kind != EntityKind::Task || !rows.isArray())
                return failure(status, 400, QStringLiteral("只能为任务指定有效的提醒时间。"));
            for (const QJsonValue &row : rows.toArray()) {
                QDateTime trigger;
                if (!entitycodec::readDate(row, &trigger, nullptr) || !trigger.isValid())
                    return failure(status, 400, QStringLiteral("只能为任务指定有效的提醒时间。"));
                reminders.append(trigger);
            }
        }
        id = schedule.kind == EntityKind::Note ? store.createNote(title, list.id, sectionId)
                                               : store.createTask(title, list.id, sectionId, QString(), schedule.allDayDate,
                                               schedule.startAt, schedule.dueAt, reminderAt, schedule.recurrence,
                                               schedule.allDayEndDate, reminders, continuousReminder);
    }
    if (id.isEmpty()) return storeFailure(store, status);
    if (status) *status = 201;
    return taskResult(store, id);
}

QString applySchedule(const QJsonObject &body, Entity *draft)
{
    const QJsonValue day = body.value(QStringLiteral("allDayDate"));
    const QJsonValue end = body.value(QStringLiteral("allDayEndDate"));
    const QJsonValue start = body.value(QStringLiteral("startAtUtcMs"));
    const QJsonValue due = body.value(QStringLiteral("dueAtUtcMs"));
    const QJsonValue recurrence = body.value(QStringLiteral("recurrence"));
    if (day.isUndefined() && end.isUndefined() && start.isUndefined() && due.isUndefined() && recurrence.isUndefined()) return {};
    if (draft->kind != EntityKind::Task) return QStringLiteral("笔记不支持任务日期和重复规则。");
    // 全天结束日期与开始日期一样只接受 ISO 日期或 null；数字、布尔、数组等类型一律拒绝。
    if ((!day.isUndefined() && !entitycodec::readAllDay(day, &draft->allDayDate, nullptr))
        || (!end.isUndefined() && !entitycodec::readAllDay(end, &draft->allDayEndDate, nullptr))
        || (!start.isUndefined() && !entitycodec::readDate(start, &draft->startAt, nullptr))
        || (!due.isUndefined() && !entitycodec::readDate(due, &draft->dueAt, nullptr)))
        return QStringLiteral("请使用有效的全天日期、UTC 毫秒时间或 null。");
    const bool timed = draft->startAt.isValid() || draft->dueAt.isValid();
    if (draft->allDayDate.isValid() && timed) return QStringLiteral("全天日期与具体时刻不能同时设置，请显式清空另一项。");
    if (draft->allDayEndDate.isValid() && !draft->allDayDate.isValid())
        return QStringLiteral("全天结束日期必须与开始日期一起设置。");
    if (draft->allDayEndDate.isValid() && draft->allDayEndDate < draft->allDayDate)
        return QStringLiteral("全天结束日期不能早于开始日期。");
    if (draft->startAt.isValid() && draft->dueAt.isValid() && draft->startAt > draft->dueAt)
        return QStringLiteral("开始时间不能晚于截止时间。");
    if (!recurrence.isUndefined()) {
        draft->recurrence = recurrence.toString().trimmed();
        if (draft->recurrence.isEmpty() || !isValidRecurrence(draft->recurrence))
            return QStringLiteral("重复规则无效。");
    }
    if (!draft->allDayDate.isValid() && !timed && draft->recurrence != QStringLiteral("none"))
        return QStringLiteral("重复任务必须指定日期或时间。");
    if (!draft->recurrence.isEmpty() && draft->recurrence != QStringLiteral("none")) {
        recurrence::Rule parsed;
        if (recurrence::parse(draft->recurrence, &parsed) && parsed.kind != recurrence::Kind::None
            && recurrence::usesCalendar(parsed)) {
            QDate anchorDate = draft->allDayDate;
            if (!anchorDate.isValid()) {
                const QDateTime plan = draft->dueAt.isValid() ? draft->dueAt : draft->startAt;
                if (plan.isValid()) anchorDate = toAppTime(plan).date();
            }
            QString coverageError;
            if (!recurrence::validateDateCoverage(parsed, anchorDate, &coverageError))
                return coverageError;
        }
    }
    return {};
}

QString applyEdits(const TaskStore &store, const QJsonObject &body, Entity *draft)
{
    if (body.size() < 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("title"),
            QStringLiteral("body"), QStringLiteral("starred"), QStringLiteral("priority"), QStringLiteral("listId"),
            QStringLiteral("tags"), QStringLiteral("sectionId"), QStringLiteral("allDayDate"), QStringLiteral("allDayEndDate"),
            QStringLiteral("startAtUtcMs"), QStringLiteral("dueAtUtcMs"), QStringLiteral("recurrence"),
            QStringLiteral("reminders"), QStringLiteral("continuousReminder"), QStringLiteral("clearPrimaryReminder")}))
        return QStringLiteral("缺少修改内容或包含不支持的字段。");
    if (body.contains(QStringLiteral("reminders")) && body.contains(QStringLiteral("clearPrimaryReminder")))
        return QStringLiteral("提醒数组不能与清除主提醒同时提交。");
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
    if (body.contains(QStringLiteral("listId"))) {
        const auto value = body.value(QStringLiteral("listId"));
        if (body.contains(QStringLiteral("sectionId"))) return QStringLiteral("移动清单时不能同时保留旧分区。");
        const TaskList target = value.isString() ? findList(store, value.toString()) : TaskList();
        if (target.id.isEmpty()) return QStringLiteral("目标清单不存在。");
        if (target.archivedAtUtcMs > 0) return QStringLiteral("请先取消目标清单归档。");
        draft->listId = target.id;
        draft->sectionId.clear();
    }
    if (body.contains(QStringLiteral("sectionId"))) {
        const auto value = body.value(QStringLiteral("sectionId"));
        const QString sectionId = value.toString();
        if ((!value.isString() && !value.isNull()) || (!sectionId.isEmpty() && !isUuid(sectionId)))
            return QStringLiteral("分区编号无效。");
        if (!sectionId.isEmpty()) {
            const Section section = findSection(store, sectionId);
            if (section.id.isEmpty() || section.listId != draft->listId) return QStringLiteral("分区不属于任务所在清单。");
        }
        draft->sectionId = sectionId;
    }
    if (!priority.isUndefined()) {
        qint64 number = 0;
        if (!entitycodec::readInteger(priority, 0, 3, &number)) return QStringLiteral("优先级必须为 0 到 3 的整数。");
        draft->priority = static_cast<int>(number);
    }
    const auto clearReminder = body.value(QStringLiteral("clearPrimaryReminder"));
    if (!clearReminder.isUndefined()) {
        if (!clearReminder.isBool()) return QStringLiteral("清除主提醒必须为布尔值。");
        // 笔记的提醒只是被暂停且对页面隐藏，不能借这个开关把转回任务后要恢复的提醒删掉。
        if (clearReminder.toBool() && draft->kind != EntityKind::Task) return QStringLiteral("笔记不支持提醒。");
        if (clearReminder.toBool()) draft->reminderAt = QDateTime();
    }
    if (body.contains(QStringLiteral("reminders"))) {
        if (draft->kind != EntityKind::Task) return QStringLiteral("笔记不支持提醒。");
        const QJsonValue rows = body.value(QStringLiteral("reminders"));
        if (!rows.isArray()) return QStringLiteral("提醒必须为对象数组。");
        QHash<QString, TaskReminder> existing;
        for (const TaskReminder &row : draft->reminders) existing.insert(row.id, row);
        QSet<QString> seen;
        QVector<TaskReminder> parsed;
        for (const QJsonValue &value : rows.toArray()) {
            if (!value.isObject()) return QStringLiteral("提醒必须为对象数组。");
            const QJsonObject object = value.toObject();
            if (!onlyFields(object, {QStringLiteral("id"), QStringLiteral("triggerAtUtcMs")})
                || !object.contains(QStringLiteral("triggerAtUtcMs")))
                return QStringLiteral("提醒项包含不支持的字段。");
            QString id;
            if (object.contains(QStringLiteral("id"))) {
                const QJsonValue idValue = object.value(QStringLiteral("id"));
                id = idValue.toString();
                if (!idValue.isString() || !isUuid(id) || !existing.contains(id) || seen.contains(id))
                    return QStringLiteral("提醒编号无效或不属于当前任务。");
                seen.insert(id);
            }
            QDateTime trigger;
            if (!entitycodec::readDate(object.value(QStringLiteral("triggerAtUtcMs")), &trigger, nullptr)
                || !trigger.isValid())
                return QStringLiteral("提醒时间必须为有效的 UTC 毫秒整数。");
            TaskReminder row;
            if (!id.isEmpty()) row = existing.value(id);
            row.triggerAt = trigger.toUTC();
            parsed.append(row);
        }
        // 完整替换草稿数组；不修改 reminderAt 门面，由 prepareSave 统一 diff、分配 UUID、
        // 失效旧投递并在同一次 commit 中写入。
        draft->reminders = parsed;
    }
    if (body.contains(QStringLiteral("continuousReminder"))) {
        if (!body.value(QStringLiteral("continuousReminder")).isBool())
            return QStringLiteral("持续提醒必须为布尔值。");
        if (draft->kind != EntityKind::Task) return QStringLiteral("笔记不支持持续提醒。");
        draft->continuousReminder = body.value(QStringLiteral("continuousReminder")).toBool();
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
        const QString message = applyEdits(store, body, &task);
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
            if (body.size() != 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("done"),
                    QStringLiteral("text")}))
                return failure(status, 400, QStringLiteral("检查项修改包含不支持的字段。"));
            if (body.contains(QStringLiteral("done"))) {
                if (!done.isBool()) return failure(status, 400, QStringLiteral("请提交布尔值形式的检查项完成状态。"));
                if (!store.setChecklistDone(itemId, done.toBool())) return storeFailure(store, status);
            } else {
                const QString text = body.value(QStringLiteral("text")).toString().trimmed();
                if (!validName(text, 32767)) return failure(status, 400, QStringLiteral("请输入非空的单行检查项。"));
                if (!store.setChecklistText(itemId, text)) return storeFailure(store, status);
            }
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

QJsonObject duplicateTask(TaskStore &store, const Entity &task, const QJsonObject &body, int *status)
{
    if (body.size() != 1)
        return failure(status, 400, QStringLiteral("创建副本仅接受版本号。"));
    const auto error = checkRevision(body, store.entityRevisions().value(task.id), status);
    if (!error.isEmpty()) return error;
    if (task.deleted) return failure(status, 409, QStringLiteral("请先恢复任务。"));
    if (store.isListArchived(task.listId)) return failure(status, 409, QStringLiteral("请先取消清单归档。"));
    // 新 id、重置状态、检查项换新 id、提醒/附件/桌面便签不复制等语义全部由 Store 的 cloneTask 决定，
    // Web 层不重实现；这里只负责校验并返回新副本。
    const QString created = store.cloneTask(task.id);
    if (created.isEmpty()) return storeFailure(store, status);
    if (status) *status = 201;
    return taskResult(store, created);
}

QJsonObject convertTask(TaskStore &store, const Entity &task, const QJsonObject &body, int *status)
{
    if (body.size() != 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("kind")}))
        return failure(status, 400, QStringLiteral("类型转换需要版本号和目标类型。"));
    const auto error = checkRevision(body, store.entityRevisions().value(task.id), status);
    if (!error.isEmpty()) return error;
    const QJsonValue kind = body.value(QStringLiteral("kind"));
    if (!kind.isString() || (kind.toString() != QStringLiteral("task") && kind.toString() != QStringLiteral("note")))
        return failure(status, 400, QStringLiteral("目标类型无效。"));
    const EntityKind target = entityKindFromName(kind.toString());
    if (target == task.kind) return failure(status, 400, QStringLiteral("内容已经是该类型。"));
    if (task.deleted) return failure(status, 409, QStringLiteral("请先恢复任务。"));
    if (store.isListArchived(task.listId)) return failure(status, 409, QStringLiteral("请先取消清单归档。"));
    // Store 内单事务原地改 kind，不删除重建：正文、日程、提醒、重复、清单项、附件全部保留，
    // 笔记期间只是暂停，转回任务后恢复。父子限制沿用 Store 的拒绝规则。
    if (!store.convertKind(task.id, target)) {
        if (store.lastError().endsWith(QStringLiteral("不能转为笔记")))
            return failure(status, 409, QStringLiteral("子任务或含有子任务的内容不能转为笔记。"));
        return storeFailure(store, status);
    }
    return taskResult(store, task.id);
}

QJsonObject dropTask(TaskStore &store, const QString &id, const QJsonObject &body, int *status)
{
    // 新树拖放合约：不含 orderedIds 时按 {targetId,placement,mode,listId?,sectionId?,version} 分派。
    if (!body.contains(QStringLiteral("orderedIds"))) {
        if (!onlyFields(body, {QStringLiteral("targetId"), QStringLiteral("placement"), QStringLiteral("mode"),
                QStringLiteral("listId"), QStringLiteral("sectionId"), QStringLiteral("version")}))
            return failure(status, 400, QStringLiteral("拖放请求包含不支持的字段。"));
        const QJsonValue modeValue = body.value(QStringLiteral("mode"));
        if (!modeValue.isString())
            return failure(status, 400, QStringLiteral("拖放模式无效。"));
        const QString mode = modeValue.toString();
        if (mode != QStringLiteral("manual") && mode != QStringLiteral("siblings") && mode != QStringLiteral("pinned"))
            return failure(status, 400, QStringLiteral("拖放模式无效。"));
        const QJsonValue placementValue = body.value(QStringLiteral("placement"));
        if (!placementValue.isString())
            return failure(status, 400, QStringLiteral("拖放落点无效。"));
        const QString placement = placementValue.toString();
        if (placement != QStringLiteral("before") && placement != QStringLiteral("after")
            && placement != QStringLiteral("inside") && placement != QStringLiteral("section"))
            return failure(status, 400, QStringLiteral("拖放落点无效。"));
        if ((mode == QStringLiteral("pinned") || mode == QStringLiteral("siblings"))
            && placement != QStringLiteral("before") && placement != QStringLiteral("after"))
            return failure(status, 400, QStringLiteral("置顶或同级排序模式仅支持前后落点。"));

        const QJsonValue versionValue = body.value(QStringLiteral("version"));
        if (!versionValue.isString())
            return failure(status, 400, QStringLiteral("请提供十进制字符串格式的快照版本号。"));
        const QString versionText = versionValue.toString();
        bool versionOk = false;
        const qint64 expectedVersion = versionText.toLongLong(&versionOk);
        if (!versionOk || expectedVersion < 1 || versionText != QString::number(expectedVersion))
            return failure(status, 400, QStringLiteral("请提供十进制字符串格式的快照版本号。"));

        const auto optionalIdField = [&body](const QString &key) {
            if (!body.contains(key)) return true;
            const QJsonValue value = body.value(key);
            return value.isString() && (value.toString().isEmpty() || isUuid(value.toString()));
        };
        if (!optionalIdField(QStringLiteral("listId")) || !optionalIdField(QStringLiteral("sectionId")))
            return failure(status, 400, QStringLiteral("拖放清单或分区编号无效。"));

        QString targetId;
        QString targetListId, targetSectionId;
        if (placement == QStringLiteral("section")) {
            targetListId = body.value(QStringLiteral("listId")).toString();
            if (!body.value(QStringLiteral("listId")).isString() || !isUuid(targetListId))
                return failure(status, 400, QStringLiteral("请提供有效的目标清单编号。"));
            targetSectionId = body.value(QStringLiteral("sectionId")).toString();
            // targetId 允许省略或空；非空字符串不作定位锚点，section 固定 append 根。
            if (body.contains(QStringLiteral("targetId")) && !body.value(QStringLiteral("targetId")).isString())
                return failure(status, 400, QStringLiteral("拖放目标编号必须为字符串。"));
        } else {
            const QJsonValue targetValue = body.value(QStringLiteral("targetId"));
            if (!targetValue.isString() || !isUuid(targetValue.toString()))
                return failure(status, 400, QStringLiteral("目标编号无效。"));
            targetId = targetValue.toString();
        }

        if (!store.moveEntityForTreeDrop(id, targetId, placement, mode, targetListId, targetSectionId, versionText)) {
            const QString message = store.lastError();
            if (message.isEmpty() || message == QStringLiteral("拖放保存失败，请重试。")
                || message.startsWith(QStringLiteral("数据库操作失败"))
                || message.endsWith(QStringLiteral("已被其他操作修改，请重新加载")))
                return storeFailure(store, status);
            return failure(status, 409, message);
        }
        return snapshot(store);
    }

    // 旧 orderedIds 兼容路径：严格沿用原有字段白名单，混传任何新合约字段都在上面被拒绝。
    if (!onlyFields(body, {QStringLiteral("orderedIds"), QStringLiteral("targetSection"),
            QStringLiteral("targetDate"), QStringLiteral("pinned"), QStringLiteral("detachParent"),
            QStringLiteral("adjustDate"), QStringLiteral("adjustPinned"), QStringLiteral("targetParentId")}))
        return failure(status, 400, QStringLiteral("拖放请求包含不支持的字段。"));
    const auto rows = body.value(QStringLiteral("orderedIds"));
    if (!rows.isArray() || rows.toArray().isEmpty() || rows.toArray().size() > 5000)
        return failure(status, 400, QStringLiteral("目标段顺序必须包含 1 到 5000 个任务。"));
    QStringList orderedIds;
    for (const QJsonValue &row : rows.toArray()) {
        if (!row.isString() || !isUuid(row.toString()))
            return failure(status, 400, QStringLiteral("目标段包含无效的任务编号。"));
        orderedIds.append(row.toString());
    }
    const QString section = body.value(QStringLiteral("targetSection")).toString();
    const bool listSection = section.startsWith(QStringLiteral("list:")) && isUuid(section.mid(5));
    const bool namedSection = section == QStringLiteral("pinned") || section == QStringLiteral("upcoming")
        || section == QStringLiteral("undated") || section == QStringLiteral("notes") || TaskDrop::isTimeSection(section);
    if (!listSection && !namedSection) return failure(status, 400, QStringLiteral("拖放目标分区无效。"));
    for (const QString &key : {QStringLiteral("pinned"), QStringLiteral("detachParent"),
         QStringLiteral("adjustDate"), QStringLiteral("adjustPinned")}) {
        if (body.contains(key) && !body.value(key).isBool())
            return failure(status, 400, QStringLiteral("拖放开关必须为布尔值。"));
    }
    QDate targetDate;
    if (body.contains(QStringLiteral("targetDate"))
        && !entitycodec::readAllDay(body.value(QStringLiteral("targetDate")), &targetDate, nullptr))
        return failure(status, 400, QStringLiteral("拖放目标日期无效。"));
    const QString parent = body.value(QStringLiteral("targetParentId")).toString();
    if (body.contains(QStringLiteral("targetParentId"))
        && (!body.value(QStringLiteral("targetParentId")).isString() || (!parent.isEmpty() && !isUuid(parent))))
        return failure(status, 400, QStringLiteral("目标父任务编号无效。"));

    // 防平表覆盖：Web 旧路径只允许整批 orderedIds 属于同一个真实兄弟域（非根同父同清单；
    // 根同清单同分区）。混有子任务、异父子项或跨分区根的平表直接 409 零写入；
    // 若带 targetParentId，整批还必须已经是该父项的直接子项，避免根序列排序改写他人 sortOrder。
    QString scopeKey;
    bool firstScope = true;
    for (const QString &entityId : orderedIds) {
        const Entity row = store.entity(entityId);
        if (row.id.isEmpty()) return failure(status, 409, QStringLiteral("拖放目标已变化或不符合排序规则，请刷新后重试。"));
        const QString key = row.parentId.isEmpty()
            ? QStringLiteral("root\n") + row.listId + QLatin1Char('\n') + row.sectionId
            : QStringLiteral("child\n") + row.listId + QLatin1Char('\n') + row.parentId;
        if (firstScope) { scopeKey = key; firstScope = false; }
        else if (scopeKey != key)
            return failure(status, 409, QStringLiteral("旧版排序不能跨不同兄弟范围重排，请刷新后重试。"));
        if (!parent.isEmpty() && row.parentId != parent)
            return failure(status, 409, QStringLiteral("旧版设父排序不能改写非目标父项子序列，请改用移入落点。"));
    }

    const bool saved = store.moveEntityForDrop(id, orderedIds, section, targetDate,
        body.value(QStringLiteral("pinned")).toBool(), body.value(QStringLiteral("detachParent")).toBool(),
        !body.contains(QStringLiteral("adjustDate")) || body.value(QStringLiteral("adjustDate")).toBool(),
        !body.contains(QStringLiteral("adjustPinned")) || body.value(QStringLiteral("adjustPinned")).toBool(), parent);
    if (!saved) return failure(status, 409, QStringLiteral("拖放目标已变化或不符合排序规则，请刷新后重试。"));
    return snapshot(store);
}

QJsonObject saveList(TaskStore &store, QString id, const QJsonObject &body, int *status)
{
    const QString name = body.value(QStringLiteral("name")).toString().trimmed();
    if (id.isEmpty()) {
        const QString folderId = body.value(QStringLiteral("folderId")).toString();
        const QString icon = body.value(QStringLiteral("icon")).toString();
        const QString color = body.value(QStringLiteral("color")).toString();
        if (!onlyFields(body, {QStringLiteral("name"), QStringLiteral("folderId"), QStringLiteral("icon"), QStringLiteral("color")})
            || !validName(name, kListNameMaxLength)
            || (body.contains(QStringLiteral("folderId")) && !body.value(QStringLiteral("folderId")).isString())
            || (body.contains(QStringLiteral("icon")) && !body.value(QStringLiteral("icon")).isString())
            || (body.contains(QStringLiteral("color")) && !body.value(QStringLiteral("color")).isString())
            || (!folderId.isEmpty() && (!isUuid(folderId) || findFolder(store, folderId).id.isEmpty()))
            || !isValidListIcon(icon) || !isValidListColor(color))
            return failure(status, 400, QStringLiteral("清单名称、文件夹或外观不正确。"));
        id = store.createList(name, folderId, EntityKind::Task, icon, color);
        if (id.isEmpty()) return storeFailure(store, status);
        if (status) *status = 201;
    } else {
        TaskList list = findList(store, id);
        if (list.id.isEmpty()) return failure(status, 404, QStringLiteral("清单不存在。"));
        const auto error = checkRevision(body, list.revision, status);
        if (!error.isEmpty()) return error;
        if (list.inbox) return failure(status, 400, QStringLiteral("收集箱不支持外观或归档编辑。"));
        if (body.contains(QStringLiteral("pinned"))) {
            if (body.size() != 2 || !body.value(QStringLiteral("pinned")).isBool())
                return failure(status, 400, QStringLiteral("请单独提交布尔值形式的清单置顶状态。"));
            if (!store.setListPinned(id, body.value(QStringLiteral("pinned")).toBool()))
                return storeFailure(store, status);
        } else if (body.value(QStringLiteral("archived")).isBool()) {
            if (body.size() != 2) return failure(status, 400, QStringLiteral("请单独提交清单归档状态。"));
            if (!store.setListArchived(id, body.value(QStringLiteral("archived")).toBool()))
                return storeFailure(store, status);
        } else {
            if (body.size() < 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("name"),
                    QStringLiteral("folderId"), QStringLiteral("icon"), QStringLiteral("color")}))
                return failure(status, 400, QStringLiteral("清单修改包含不支持的字段。"));
            if (body.contains(QStringLiteral("name"))) {
                if (!body.value(QStringLiteral("name")).isString() || !validName(name, kListNameMaxLength))
                    return failure(status, 400, QStringLiteral("清单名称不正确。"));
                list.name = name;
            }
            if (body.contains(QStringLiteral("icon"))) {
                if (!body.value(QStringLiteral("icon")).isString()) return failure(status, 400, QStringLiteral("清单图标不正确。"));
                list.icon = body.value(QStringLiteral("icon")).toString();
            }
            if (body.contains(QStringLiteral("color"))) {
                if (!body.value(QStringLiteral("color")).isString()) return failure(status, 400, QStringLiteral("清单颜色不正确。"));
                list.color = body.value(QStringLiteral("color")).toString();
            }
            if (body.contains(QStringLiteral("folderId"))) {
                if (!body.value(QStringLiteral("folderId")).isString()) return failure(status, 400, QStringLiteral("文件夹编号不正确。"));
                list.folderId = body.value(QStringLiteral("folderId")).toString();
            }
            if ((!list.folderId.isEmpty() && (!isUuid(list.folderId) || findFolder(store, list.folderId).id.isEmpty()))
                || !isValidListIcon(list.icon) || !isValidListColor(list.color))
                return failure(status, 400, QStringLiteral("清单文件夹或外观不正确。"));
            if (!store.saveList(list)) return storeFailure(store, status);
        }
    }
    return {{QStringLiteral("list"), listJson(findList(store, id))}};
}

QJsonObject saveFolder(TaskStore &store, const QString &id, const QJsonObject &body, int *status)
{
    QString name = body.value(QStringLiteral("name")).toString().trimmed();
    if (id.isEmpty()) {
        const QString icon = body.value(QStringLiteral("icon")).toString();
        if (!onlyFields(body, {QStringLiteral("name"), QStringLiteral("icon")})
            || !validName(name, kListNameMaxLength)
            || (body.contains(QStringLiteral("icon")) && !body.value(QStringLiteral("icon")).isString())
            || !isValidListIcon(icon))
            return failure(status, 400, QStringLiteral("文件夹名称或图标不正确。"));
        const QString created = store.createFolder(name, icon);
        if (created.isEmpty()) return storeFailure(store, status);
        if (status) *status = 201;
        return {{QStringLiteral("folder"), folderJson(findFolder(store, created))}};
    }
    Folder folder = findFolder(store, id);
    if (folder.id.isEmpty()) return failure(status, 404, QStringLiteral("文件夹不存在。"));
    const auto error = checkRevision(body, folder.revision, status);
    if (!error.isEmpty()) return error;
    if (body.size() < 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("name"), QStringLiteral("icon")}))
        return failure(status, 400, QStringLiteral("文件夹修改包含不支持的字段。"));
    if (body.contains(QStringLiteral("name"))) {
        if (!body.value(QStringLiteral("name")).isString() || !validName(name, kListNameMaxLength))
            return failure(status, 400, QStringLiteral("文件夹名称不正确。"));
        folder.name = name;
    }
    if (body.contains(QStringLiteral("icon"))) {
        if (!body.value(QStringLiteral("icon")).isString()) return failure(status, 400, QStringLiteral("文件夹图标不正确。"));
        folder.icon = body.value(QStringLiteral("icon")).toString();
    }
    if (!isValidListIcon(folder.icon)) return failure(status, 400, QStringLiteral("文件夹图标不正确。"));
    if (!store.saveFolder(folder)) return storeFailure(store, status);
    return {{QStringLiteral("folder"), folderJson(findFolder(store, id))}};
}

QJsonObject saveSection(TaskStore &store, const QString &id, const QJsonObject &body, int *status)
{
    const QString name = body.value(QStringLiteral("name")).toString().trimmed();
    if (id.isEmpty()) {
        const QString listId = body.value(QStringLiteral("listId")).toString();
        const TaskList list = findList(store, listId);
        if (!onlyFields(body, {QStringLiteral("listId"), QStringLiteral("name")})
            || !isUuid(listId) || list.id.isEmpty() || list.inbox || list.archivedAtUtcMs > 0
            || !validName(name, kListNameMaxLength))
            return failure(status, 400, QStringLiteral("分区名称或所属清单不正确。"));
        const QString created = store.createSection(listId, name);
        if (created.isEmpty()) return storeFailure(store, status);
        if (status) *status = 201;
        return {{QStringLiteral("section"), sectionJson(findSection(store, created))}};
    }
    Section section = findSection(store, id);
    if (section.id.isEmpty()) return failure(status, 404, QStringLiteral("分区不存在。"));
    const auto error = checkRevision(body, section.revision, status);
    if (!error.isEmpty()) return error;
    if (body.size() != 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("name")})
        || !body.value(QStringLiteral("name")).isString() || !validName(name, kListNameMaxLength))
        return failure(status, 400, QStringLiteral("分区名称或版本号不正确。"));
    if (!store.renameSection(id, name)) return storeFailure(store, status);
    return {{QStringLiteral("section"), sectionJson(findSection(store, id))}};
}

QJsonObject duplicateList(TaskStore &store, const TaskList &list, const QJsonObject &body, int *status)
{
    const auto error = checkRevision(body, list.revision, status);
    if (!error.isEmpty()) return error;
    if (list.inbox) return failure(status, 400, QStringLiteral("收集箱不可复制。"));
    if (body.size() != 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("mode")}))
        return failure(status, 400, QStringLiteral("复制清单需要版本号和复制模式。"));
    const QJsonValue modeValue = body.value(QStringLiteral("mode"));
    const QString mode = modeValue.toString();
    if (!modeValue.isString() || (mode != QStringLiteral("active")
            && mode != QStringLiteral("all-preserve") && mode != QStringLiteral("all-reset")))
        return failure(status, 400, QStringLiteral("复制模式无效。"));
    const QString created = store.cloneList(list.id, mode);
    if (created.isEmpty()) return storeFailure(store, status);
    if (status) *status = 201;
    return {{QStringLiteral("list"), listJson(findList(store, created))},
            {QStringLiteral("snapshot"), snapshot(store)}};
}

QJsonObject createFilter(TaskStore &store, const QJsonObject &body, int *status)
{
    if (body.size() != 2 || !onlyFields(body, {QStringLiteral("name"), QStringLiteral("spec")}))
        return failure(status, 400, QStringLiteral("创建过滤器需要名称和条件。"));
    const QJsonValue nameValue = body.value(QStringLiteral("name"));
    if (!nameValue.isString()) return failure(status, 400, QStringLiteral("过滤器名称不正确。"));
    const QString name = nameValue.toString().trimmed();
    if (!validName(name, 64))
        return failure(status, 400, QStringLiteral("过滤器名称必须为 1 到 64 个字符。"));
    const QJsonValue specValue = body.value(QStringLiteral("spec"));
    if (!specValue.isObject()) return failure(status, 400, QStringLiteral("过滤器条件必须是对象。"));
    QJsonObject normalized;
    QString specError;
    if (!filterspec::normalize(specValue.toObject(), &normalized, &specError))
        return failure(status, 400, specError.isEmpty() ? QStringLiteral("过滤器条件无效。") : specError);
    const QString specJson = QString::fromUtf8(QJsonDocument(normalized).toJson(QJsonDocument::Compact));
    const QString id = store.createViewDef(name, specJson);
    if (id.isEmpty()) return storeFailure(store, status);
    ViewDef row;
    QJsonObject savedSpec;
    if (!findLegalFilter(store, id, &row, &savedSpec)) return failure(status, 500, QStringLiteral("过滤器保存失败。"));
    if (status) *status = 201;
    return {{QStringLiteral("filter"), filterJson(row, savedSpec)}};
}

QJsonObject updateFilter(TaskStore &store, const QString &id, const QJsonObject &body, int *status)
{
    ViewDef current;
    QJsonObject currentSpec;
    if (!findLegalFilter(store, id, &current, &currentSpec))
        return failure(status, 404, QStringLiteral("过滤器不存在。"));
    const auto error = checkRevision(body, current.revision, status);
    if (!error.isEmpty()) return error;
    if (body.size() < 2 || !onlyFields(body, {QStringLiteral("revision"), QStringLiteral("name"), QStringLiteral("spec")}))
        return failure(status, 400, QStringLiteral("过滤器修改包含不支持的字段或缺少修改内容。"));
    ViewDef updated = current;
    if (body.contains(QStringLiteral("name"))) {
        if (!body.value(QStringLiteral("name")).isString())
            return failure(status, 400, QStringLiteral("过滤器名称不正确。"));
        updated.name = body.value(QStringLiteral("name")).toString().trimmed();
        if (!validName(updated.name, 64))
            return failure(status, 400, QStringLiteral("过滤器名称必须为 1 到 64 个字符。"));
    }
    if (body.contains(QStringLiteral("spec"))) {
        if (!body.value(QStringLiteral("spec")).isObject())
            return failure(status, 400, QStringLiteral("过滤器条件必须是对象。"));
        QJsonObject normalized;
        QString specError;
        if (!filterspec::normalize(body.value(QStringLiteral("spec")).toObject(), &normalized, &specError))
            return failure(status, 400, specError.isEmpty() ? QStringLiteral("过滤器条件无效。") : specError);
        updated.specJson = QString::fromUtf8(QJsonDocument(normalized).toJson(QJsonDocument::Compact));
    }
    if (!store.saveViewDef(updated)) return storeFailure(store, status);
    ViewDef row;
    QJsonObject savedSpec;
    if (!findLegalFilter(store, id, &row, &savedSpec))
        return failure(status, 500, QStringLiteral("过滤器保存失败。"));
    return {{QStringLiteral("filter"), filterJson(row, savedSpec)}};
}

QJsonObject deleteFilter(TaskStore &store, const QString &id, const QJsonObject &body, int *status)
{
    ViewDef current;
    QJsonObject ignoredSpec;
    if (!findLegalFilter(store, id, &current, &ignoredSpec))
        return failure(status, 404, QStringLiteral("过滤器不存在。"));
    if (body.size() != 1) return failure(status, 400, QStringLiteral("删除过滤器仅接受版本号。"));
    const auto error = checkRevision(body, current.revision, status);
    if (!error.isEmpty()) return error;
    if (!store.deleteViewDef(id)) return storeFailure(store, status);
    return snapshot(store);
}

QJsonObject openAttachment(TaskStore &store, const Entity &task, const QString &attachmentId,
                           const QJsonObject &body, int *status)
{
    if (body.size() != 1 || !body.value(QStringLiteral("revision")).isString())
        return failure(status, 400, QStringLiteral("打开附件仅接受版本号。"));
    const auto error = checkRevision(body, store.entityRevisions().value(task.id), status);
    if (!error.isEmpty()) return error;
    bool owned = false;
    for (const Attachment &row : store.attachments(task.id))
        if (row.id == attachmentId) { owned = true; break; }
    if (!owned) return failure(status, 404, QStringLiteral("该任务没有此附件。"));
    if (!store.openAttachment(attachmentId))
        return failure(status, 409, QStringLiteral("附件文件不可用或无法打开，请刷新后重试。"));
    if (status) *status = 200;
    return {{QStringLiteral("ok"), true}};
}

} // namespace

WebTaskApi::WebTaskApi(TaskStore *store, QObject *parent) : QObject(parent), m_store(store)
{
    if (store) {
        connect(store, &TaskStore::taskChanged, this, &WebTaskApi::snapshotChanged);
        connect(store, &TaskStore::tasksReset, this, &WebTaskApi::snapshotChanged);
    }
    // KylinMemoApp 以 new WebTaskApi(m_store, m_web) 构造：挂到 LocalWebServer 专用二进制
    // 分派上，绕开外层 setHandler/setUploadHandler 的 flushAll 与 m_updateBusy 包装。
    if (auto *server = qobject_cast<LocalWebServer *>(parent)) attachAvatarHandler(server);
}

WebTaskApi::~WebTaskApi()
{
    if (m_avatarServer) m_avatarServer->setBinaryHandler({});
}

void WebTaskApi::attachAvatarHandler(LocalWebServer *server)
{
    if (!server) return;
    m_avatarServer = server;
    QPointer<WebTaskApi> self(this);
    server->setBinaryHandler([self](const QByteArray &method, const QByteArray &contentType,
                                    const QByteArray &body, QByteArray *mime, int *status) {
        if (!self) {
            if (mime) mime->clear();
            if (status) *status = 503;
            return QByteArray();
        }
        return self->handleAvatar(method, contentType, body, mime, status);
    });
}

QByteArray WebTaskApi::handleAvatar(const QByteArray &method, const QByteArray &contentType,
                                    const QByteArray &body, QByteArray *mime, int *status)
{
    if (mime) mime->clear();
    if (status) *status = 200;
    if (QThread::currentThread() != thread()) {
        if (status) *status = 503;
        if (mime) *mime = "application/json; charset=utf-8";
        return QJsonDocument(QJsonObject{{QStringLiteral("error"), QStringLiteral("头像服务暂不可用。")}})
            .toJson(QJsonDocument::Compact);
    }

    ProfileAvatarStore::Outcome outcome;
    if (method == "GET") {
        outcome = m_avatars.read();
    } else if (method == "PUT") {
        outcome = m_avatars.store(contentType, body);
    } else if (method == "DELETE") {
        outcome = m_avatars.remove();
    } else {
        outcome.status = 405;
        outcome.error = QStringLiteral("不支持此请求方法。");
    }

    if (outcome.status == 204) {
        if (status) *status = 204;
        return QByteArray();
    }
    if (outcome.status == 200 && outcome.binaryPng && !outcome.png.isEmpty()) {
        if (status) *status = 200;
        if (mime) *mime = "image/png";
        return outcome.png;
    }
    if (outcome.status == 200 && (method == "PUT" || method == "DELETE") && m_avatarChoiceResetHandler)
        m_avatarChoiceResetHandler();
    if (status) *status = outcome.status;
    if (mime) *mime = "application/json; charset=utf-8";
    const QJsonObject json = outcome.status == 200
        ? QJsonObject{{QStringLiteral("ok"), true}}
        : QJsonObject{{QStringLiteral("error"), outcome.error}};
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

void WebTaskApi::setDesktopHandler(std::function<bool(const QString &, bool)> handler)
{
    m_desktopHandler = std::move(handler);
}

void WebTaskApi::setSettingsHandler(std::function<QJsonObject(const QByteArray &, const QJsonObject &, int *)> handler)
{
    m_settingsHandler = std::move(handler);
}

void WebTaskApi::setAvatarChoiceResetHandler(std::function<void()> handler)
{
    m_avatarChoiceResetHandler = std::move(handler);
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
    if (parts.first() == QStringLiteral("statistics")) {
        if (parts.size() != 1) return notFound();
        if (method != "POST") return wrongMethod();
        const auto items = body.value(QStringLiteral("checklist"));
        if (body.size() != 3 || !onlyFields(body, {QStringLiteral("title"), QStringLiteral("body"), QStringLiteral("checklist")})
            || !body.value(QStringLiteral("title")).isString() || !body.value(QStringLiteral("body")).isString()
            || !items.isArray())
            return failure(status, 400, QStringLiteral("请提供标题、正文和检查项文本。"));
        QStringList checklist;
        for (const auto &item : items.toArray()) {
            if (!item.isString()) return failure(status, 400, QStringLiteral("检查项文本必须为字符串。"));
            checklist.append(item.toString());
        }
        const TextStatistics stats = statisticsFromPlainText(body.value(QStringLiteral("title")).toString(),
            statisticsPlainText(body.value(QStringLiteral("body")).toString()), checklist);
        return {{QStringLiteral("words"), stats.words}, {QStringLiteral("characters"), stats.characters}};
    }
    if (parts.first() == QStringLiteral("folders")) {
        if (parts.size() > 2 || (parts.size() == 1 && method != "POST")
            || (parts.size() == 2 && method != "PATCH" && method != "DELETE")) return wrongMethod();
        if (parts.size() == 1 || method == "PATCH") return saveFolder(*m_store, parts.value(1), body, status);
        const Folder folder = findFolder(*m_store, parts.at(1));
        if (folder.id.isEmpty()) return failure(status, 404, QStringLiteral("文件夹不存在。"));
        if (body.size() != 1) return failure(status, 400, QStringLiteral("删除文件夹仅接受版本号。"));
        const auto error = checkRevision(body, folder.revision, status);
        if (!error.isEmpty()) return error;
        if (!m_store->deleteFolder(folder.id)) return storeFailure(*m_store, status);
        return snapshot(*m_store);
    }
    if (parts.first() == QStringLiteral("sections")) {
        if (parts.size() > 2 || (parts.size() == 1 && method != "POST")
            || (parts.size() == 2 && method != "PATCH" && method != "DELETE")) return wrongMethod();
        if (parts.size() == 1 || method == "PATCH") return saveSection(*m_store, parts.value(1), body, status);
        const Section section = findSection(*m_store, parts.at(1));
        if (section.id.isEmpty()) return failure(status, 404, QStringLiteral("分区不存在。"));
        if (body.size() != 1) return failure(status, 400, QStringLiteral("删除分区仅接受版本号。"));
        const auto error = checkRevision(body, section.revision, status);
        if (!error.isEmpty()) return error;
        if (!m_store->deleteSection(section.id)) return storeFailure(*m_store, status);
        return snapshot(*m_store);
    }
    if (parts.first() == QStringLiteral("filters")) {
        if (parts.size() > 2) return notFound();
        if (parts.size() == 1) {
            if (method != "POST") return wrongMethod();
            return createFilter(*m_store, body, status);
        }
        if (method != "PATCH" && method != "DELETE") return wrongMethod();
        if (method == "PATCH") return updateFilter(*m_store, parts.at(1), body, status);
        return deleteFilter(*m_store, parts.at(1), body, status);
    }
    if (parts.first() == QStringLiteral("lists")) {
        if (parts.size() > 3) return notFound();
        if (parts.size() == 3) {
            if (parts.at(2) != QStringLiteral("duplicate")) return notFound();
            if (method != "POST") return wrongMethod();
            const TaskList list = findList(*m_store, parts.at(1));
            if (list.id.isEmpty()) return failure(status, 404, QStringLiteral("清单不存在。"));
            return duplicateList(*m_store, list, body, status);
        }
        if ((parts.size() == 1 && method != "POST")
            || (parts.size() == 2 && method != "PATCH" && method != "DELETE")) return wrongMethod();
        if (method == "DELETE" && parts.size() == 2) {
            const TaskList list = findList(*m_store, parts.at(1));
            if (list.id.isEmpty()) return failure(status, 404, QStringLiteral("清单不存在。"));
            if (body.size() != 1) return failure(status, 400, QStringLiteral("删除清单仅接受版本号。"));
            const auto error = checkRevision(body, list.revision, status);
            if (!error.isEmpty()) return error;
            if (list.inbox) return failure(status, 400, QStringLiteral("收集箱不可删除。"));
            if (!m_store->deleteList(list.id)) return storeFailure(*m_store, status);
            return snapshot(*m_store);
        }
        return saveList(*m_store, parts.value(1), body, status);
    }
    if (parts.first() == QStringLiteral("settings")) {
        if (parts.size() != 1) return notFound();
        if (method != "GET" && method != "PUT") return wrongMethod();
        const QStringList fields{QStringLiteral("autostart"), QStringLiteral("showCompleted"),
                                 QStringLiteral("showDetails"), QStringLiteral("sidebarHidden"),
                                 QStringLiteral("calendarWeeks"), QStringLiteral("avatarChoice")};
        if (method == "PUT" && (body.isEmpty() || !onlyFields(body, fields))) return failure(status, 400, QStringLiteral("设置包含不支持的字段。"));
        if (method == "PUT") {
            for (const QString &field : fields) {
                if (field == QStringLiteral("calendarWeeks") || field == QStringLiteral("avatarChoice")) continue;
                if (body.contains(field) && !body.value(field).isBool())
                    return failure(status, 400, QStringLiteral("设置开关必须为布尔值。"));
            }
            const QJsonValue weeks = body.value(QStringLiteral("calendarWeeks"));
            if (!weeks.isUndefined() && (!weeks.isDouble() || weeks.toDouble() != weeks.toInt()
                                         || weeks.toInt() < 4 || weeks.toInt() > 6))
                return failure(status, 400, QStringLiteral("日历显示周数必须为 4、5 或 6。"));
            const QJsonValue avatarChoice = body.value(QStringLiteral("avatarChoice"));
            if (!avatarChoice.isUndefined()
                && (!avatarChoice.isString() || !profileavatar::isValidChoice(avatarChoice.toString())))
                return failure(status, 400, QStringLiteral("头像选项无效。"));
        }
        if (!m_settingsHandler) return failure(status, 503, QStringLiteral("设置服务暂不可用。"));
        return m_settingsHandler(method, body, status);
    }
    if (parts.first() == QStringLiteral("postpone")) {
        if (parts.size() != 1) return notFound();
        if (method != "POST") return wrongMethod();
        const auto ids = body.value(QStringLiteral("ids"));
        if (!onlyFields(body, {QStringLiteral("ids")}) || !ids.isArray()
            || ids.toArray().isEmpty() || ids.toArray().size() > 5000)
            return failure(status, 400, QStringLiteral("请提供要顺延的任务编号。"));
        QStringList entities;
        QSet<QString> seen;
        for (const auto &id : ids.toArray()) {
            if (!id.isString() || !isUuid(id.toString()) || seen.contains(id.toString()))
                return failure(status, 400, QStringLiteral("顺延任务编号无效或重复。"));
            seen.insert(id.toString());
            entities.append(id.toString());
        }
        if (!m_store->postponeOverdueTasks(entities, toAppTime(appNow()).date()))
            return failure(status, 409, QStringLiteral("部分任务已变化，请刷新后重试。"));
        return snapshot(*m_store);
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
        if (method != "PATCH" && method != "DELETE") return wrongMethod();
        if (method == "DELETE") {
            if (!task.deleted) return failure(status, 409, QStringLiteral("请先把任务移到回收站。"));
            if (body.size() != 1) return failure(status, 400, QStringLiteral("永久删除仅接受版本号。"));
            const auto error = checkRevision(body, m_store->entityRevisions().value(task.id), status);
            if (!error.isEmpty()) return error;
            if (!m_store->deletePermanently(task.id)) return storeFailure(*m_store, status);
            return snapshot(*m_store);
        }
        return patchTask(*m_store, task, body, status);
    }
    if (parts.at(2) == QStringLiteral("attachments")) {
        if (parts.size() != 5 || parts.at(4) != QStringLiteral("open") || !isUuid(parts.at(3)))
            return notFound();
        if (method != "POST") return wrongMethod();
        return openAttachment(*m_store, task, parts.at(3), body, status);
    }
    if (parts.at(2) == QStringLiteral("drop")) {
        if (parts.size() != 3) return notFound();
        if (method != "POST") return wrongMethod();
        return dropTask(*m_store, task.id, body, status);
    }
    if (parts.at(2) == QStringLiteral("duplicate") || parts.at(2) == QStringLiteral("convert")) {
        if (parts.size() != 3) return notFound();
        if (method != "POST") return wrongMethod();
        if (parts.at(2) == QStringLiteral("duplicate")) return duplicateTask(*m_store, task, body, status);
        return convertTask(*m_store, task, body, status);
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

QJsonObject WebTaskApi::handleUpload(const QString &path, const QByteArray &body,
                                     const QByteArray &encodedFileName, const QByteArray &revision,
                                     int *status)
{
    if (status) *status = 200;
    if (QThread::currentThread() != thread() || !m_store || m_store->thread() != thread()
        || m_store->inboxListId().isEmpty())
        return failure(status, 503, QStringLiteral("任务服务暂不可用。"));

    const QString prefix = QStringLiteral("/api/v1/tasks/");
    const QString suffix = QStringLiteral("/attachments");
    if (!path.startsWith(prefix) || !path.endsWith(suffix)
        || path.size() < prefix.size() + suffix.size())
        return failure(status, 404, QStringLiteral("接口不存在。"));
    const QString taskId = path.mid(prefix.size(), path.size() - prefix.size() - suffix.size());
    if (!isUuid(taskId) || path != prefix + taskId + suffix)
        return failure(status, 404, QStringLiteral("接口不存在。"));

    const Entity task = m_store->entity(taskId);
    if (task.id.isEmpty()) return failure(status, 404, QStringLiteral("任务不存在。"));

    bool revisionOk = false;
    const QString revisionText = QString::fromLatin1(revision);
    const qint64 expectedRevision = revisionText.toLongLong(&revisionOk);
    if (revision.size() > 32 || !revisionOk || expectedRevision < 1
        || revisionText != QString::number(expectedRevision))
        return failure(status, 400, QStringLiteral("请提供十进制字符串格式的版本号。"));

    if (body.isEmpty())
        return failure(status, 400, QStringLiteral("附件必须大小为 1 字节到 2 MiB。"));
    if (body.size() > attachmentcodec::kMaximumAttachmentBytes)
        return failure(status, 413, QStringLiteral("附件必须大小为 1 字节到 2 MiB。"));

    if (encodedFileName.isEmpty() || encodedFileName.size() > 4096)
        return failure(status, 400, QStringLiteral("附件文件名编码无效。"));
    QByteArray nameBytes;
    if (!decodeCanonicalBase64(encodedFileName, &nameBytes))
        return failure(status, 400, QStringLiteral("附件文件名编码无效。"));
    QString originalName;
    if (!decodeStrictUtf8(nameBytes, &originalName))
        return failure(status, 400, QStringLiteral("附件文件名编码无效。"));
    if (!AttachmentStore::isValidOriginalName(originalName))
        return failure(status, 400, QStringLiteral("附件文件名无效。"));

    if (expectedRevision != m_store->entityRevisions().value(task.id))
        return failure(status, 409, QStringLiteral("内容已被修改，请保留草稿并重新加载。"));
    if (task.deleted || m_store->isListArchived(task.listId))
        return failure(status, 409, QStringLiteral("回收站或已归档清单中的项目不能添加附件。"));

    const Attachment imported = m_store->importAttachmentBytes(task.id, originalName, body);
    if (imported.id.isEmpty()) {
        const QString message = m_store->lastError();
        if (message.contains(QStringLiteral("回收站")) || message.contains(QStringLiteral("归档")))
            return failure(status, 409, message);
        if (message.contains(QStringLiteral("文件名")))
            return failure(status, 400, message);
        if (message.contains(QStringLiteral("2 MiB")))
            return failure(status, 413, QStringLiteral("附件必须大小为 1 字节到 2 MiB。"));
        return storeFailure(*m_store, status);
    }
    if (status) *status = 201;
    return taskResult(*m_store, task.id);
}

} // namespace kl
