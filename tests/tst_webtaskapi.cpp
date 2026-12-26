#include "app/ReminderScheduler.h"
#include "app/TaskStore.h"
#include "app/WebTaskApi.h"
#include "db/Database.h"

#include <QJsonArray>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <memory>

using namespace kl;

namespace {
const QString tasks = QStringLiteral("/api/v1/tasks");
const QString lists = QStringLiteral("/api/v1/lists");
QString taskPath(const QString &id) { return tasks + QLatin1Char('/') + id; }
}

class WebTaskApiTests : public QObject
{
    Q_OBJECT
private slots:
    void init();
    void cleanup();
    void snapshotAndCreation();
    void editsMergeIntoCurrentTask();
    void revisionIsLosslessAndCheckedTwice();
    void invalidRequestsAreAtomic();
    void desktopIsDeviceLocal();
    void scheduleAndCompletion();
    void trashAndRestore();
    void listsAndSubtasks();
    void settingsCommands();
    void dropSortsAtomically();
    void organizationCommands();
    void reminderOwnershipAndDelivery();
    void checklistCommands();
    void checklistOwnershipAndState();
    void abandonAndResume();

private:
    QJsonObject request(const QByteArray &method, const QString &path, const QJsonObject &body = {})
    {
        m_status = 0;
        return m_api->handle(method, path, body, &m_status);
    }
    QJsonObject firstTask()
    {
        return request("GET", tasks).value("tasks").toArray().at(0).toObject();
    }
    QByteArray m_previousDir;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<TaskStore> m_store;
    std::unique_ptr<WebTaskApi> m_api;
    int m_status = 0;
};

void WebTaskApiTests::init()
{
    m_previousDir = qgetenv("KYLINLIST_DATA_DIR");
    m_dir.reset(new QTemporaryDir);
    QVERIFY(m_dir->isValid());
    QVERIFY(qputenv("KYLINLIST_DATA_DIR", m_dir->path().toUtf8()));
    QString error;
    QVERIFY2(Database::instance().openAt(m_dir->filePath(QStringLiteral("test.db")), &error), qPrintable(error));
    m_store.reset(new TaskStore(Database::instance().connection()));
    QVERIFY2(m_store->load(&error), qPrintable(error));
    m_api.reset(new WebTaskApi(m_store.get()));
}

void WebTaskApiTests::cleanup()
{
    m_api.reset();
    m_store.reset();
    Database::instance().close();
    if (m_previousDir.isNull()) qunsetenv("KYLINLIST_DATA_DIR");
    else qputenv("KYLINLIST_DATA_DIR", m_previousDir);
    m_dir.reset();
}

void WebTaskApiTests::snapshotAndCreation()
{
    const auto snapshot = request("GET", tasks);
    QCOMPARE(m_status, 200);
    QCOMPARE(snapshot.value("inboxId").toString(), m_store->inboxListId());
    QCOMPARE(snapshot.value("lists").toArray().size(), 1);
    QCOMPARE(snapshot.value("lists").toArray().first().toObject().value("id"), snapshot.value("inboxId"));
    QVERIFY(snapshot.value("tasks").toArray().isEmpty());
    const auto task = request("POST", tasks, {{"title", QStringLiteral("  核对报表  ")}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QVERIFY(isUuid(task.value("id").toString()));
    QCOMPARE(task.value("revision").toString(), QStringLiteral("1"));
    QCOMPARE(task.value("title").toString(), QStringLiteral("核对报表"));
    QCOMPARE(task.value("listId"), snapshot.value("inboxId"));
    QVERIFY(task.value("body").isString());
    QVERIFY(!task.value("completed").toBool(true));
    QVERIFY(!task.value("starred").toBool(true));
    QVERIFY(!task.value("desktopOpen").toBool(true));
    QCOMPARE(firstTask(), task);
    m_store.reset();
    QVERIFY(!request("GET", tasks).value("error").toString().isEmpty());
    QCOMPARE(m_status, 503);
}

void WebTaskApiTests::editsMergeIntoCurrentTask()
{
    const QString id = m_store->createTask(QStringLiteral("初稿"));
    const auto oldRevision = firstTask().value("revision");
    QSignalSpy changed(m_api.get(), &WebTaskApi::snapshotChanged);
    Entity native = m_store->entity(id);
    native.body = QStringLiteral("便签输入的正文");
    native.tags << QStringLiteral("工作");
    native.priority = 2;
    QVERIFY(m_store->saveTask(native));
    QVERIFY(!changed.isEmpty());
    const QString itemId = m_store->addChecklistItem(id, QStringLiteral("复查"));
    QVERIFY(!itemId.isEmpty());
    const auto reminder = m_store->addReminder(id, utcNow().addDays(1));
    QVERIFY(!reminder.id.isEmpty());
    const auto conflict = request("PATCH", taskPath(id), {{"revision", oldRevision}, {"body", "stale"}});
    QCOMPARE(m_status, 409);
    QVERIFY(!conflict.value("error").toString().isEmpty());
    const auto current = firstTask();
    const auto result = request("PATCH", taskPath(id), {{"revision", current.value("revision")},
        {"title", QStringLiteral("定稿")}, {"starred", true}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(result.value("starred").toBool());
    QVERIFY(current.value("revision") != result.value("revision"));
    QCOMPARE(result.value("body").toString(), native.body);
    const Entity saved = m_store->entity(id);
    QCOMPARE(saved.title, QStringLiteral("定稿"));
    QCOMPARE(saved.tags, native.tags);
    QCOMPARE(saved.priority, native.priority);
    QVERIFY(saved.pinnedAt.isValid());
    QCOMPARE(saved.checklist.size(), 1);
    QCOMPARE(saved.checklist.first().id, itemId);
    QCOMPARE(saved.reminders.size(), 1);
    QCOMPARE(saved.reminders.first().id, reminder.id);
    const QString body = QStringLiteral("## 编辑\n\n第二行\n");
    request("PATCH", taskPath(id), {{"revision", result.value("revision")}, {"body", body}, {"starred", false}});
    QCOMPARE(m_status, 200);
    QCOMPARE(m_store->entity(id).body, body);
    QVERIFY(!m_store->entity(id).pinnedAt.isValid());
}

void WebTaskApiTests::revisionIsLosslessAndCheckedTwice()
{
    const QString id = m_store->createTask(QStringLiteral("版本"));
    // 只在隔离库构造 JS 无法精确表示的版本，随后仍按正式路径读写。
    QSqlQuery seed(Database::instance().connection());
    QVERIFY(seed.exec(QStringLiteral("UPDATE entities SET revision=9007199254740993")));
    QVERIFY(m_store->load());
    const auto revision = firstTask().value("revision");
    QCOMPARE(revision.toString(), QStringLiteral("9007199254740993"));
    request("PATCH", taskPath(id), {{"revision", "9007199254740992"}, {"completed", true}});
    QCOMPARE(m_status, 409);
    // 模拟快照读取后另一写者先提交，验证仓库 CAS 失败也不会覆盖正文。
    TaskStore writer(Database::instance().connection());
    QVERIFY(writer.load());
    Entity updated = writer.entity(id);
    updated.body = QStringLiteral("已保存");
    QVERIFY(writer.saveTask(updated));
    request("PATCH", taskPath(id), {{"revision", revision}, {"body", "stale"}});
    QCOMPARE(m_status, 409);
    QVERIFY(m_store->load());
    QCOMPARE(m_store->entity(id).body, updated.body);
    QCOMPARE(firstTask().value("revision").toString(), QStringLiteral("9007199254740994"));
}

void WebTaskApiTests::invalidRequestsAreAtomic()
{
    const QList<QJsonObject> badCreates = {
        {}, {{"title", " "}}, {{"title", 1}}, {{"title", QString(501, QLatin1Char('a'))}},
        {{"title", "x"}, {"listId", false}}, {{"title", "x"}, {"completed", true}},
        {{"title", "x"}, {"allDayDate", "2026-02-29"}}
    };
    for (const auto &body : badCreates) {
        const auto result = request("POST", tasks, body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    request("POST", tasks, {{"title", "x"}, {"listId", newUuid()}});
    QCOMPARE(m_status, 404);
    QVERIFY(m_store->entities().isEmpty());
    const QString path = taskPath(m_store->createTask(QStringLiteral("不能被覆盖")));
    const auto original = firstTask();
    const QList<QJsonObject> badEdits = {
        {{"body", "x"}}, {{"revision", "1"}}, {{"revision", 1}, {"body", "x"}},
        {{"revision", "01"}, {"body", "x"}}, {{"revision", "9223372036854775808"}, {"body", "x"}},
        {{"revision", "1"}, {"title", " "}}, {{"revision", "1"}, {"title", "x"}, {"body", true}},
        {{"revision", "1"}, {"starred", 1}}, {{"revision", "1"}, {"completed", "false"}},
        {{"revision", "1"}, {"title", "x"}, {"completed", true}},
        {{"revision", "1"}, {"deleted", true}, {"body", "x"}},
        {{"revision", "1"}, {"desktopOpen", true}}, {{"revision", "1"}, {"id", newUuid()}},
        {{"revision", "1"}, {"body", "x"}, {"priority", 1.5}}, {{"revision", "1"}, {"priority", 4}},
        {{"revision", "1"}, {"tags", QJsonArray{1}}}, {{"revision", "1"}, {"recurrence", "daily"}},
        {{"revision", "1"}, {"startAtUtcMs", 500}, {"dueAtUtcMs", 100}}
    };
    for (const auto &body : badEdits) {
        const auto result = request("PATCH", path, body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    request("PATCH", taskPath(newUuid()), {{"revision", "1"}, {"completed", true}});
    QCOMPARE(m_status, 404);
    request("PATCH", path + QStringLiteral("/extra"), {{"revision", "1"}, {"completed", true}});
    QCOMPARE(m_status, 404);
    request("DELETE", path);
    QCOMPARE(m_status, 405);
    QCOMPARE(firstTask(), original);
}

void WebTaskApiTests::desktopIsDeviceLocal()
{
    const QString id = m_store->createTask(QStringLiteral("桌面任务"));
    const QString path = taskPath(id) + QStringLiteral("/desktop-note");
    DesktopNote other;
    other.entityId = id;
    other.deviceId = newUuid();
    other.geometry = QRect(25, 25, 320, 360);
    QVERIFY(m_store->saveDesktopNote(other));
    const auto original = firstTask();
    QVERIFY(!original.value("desktopOpen").toBool());
    request("PUT", path, {{"open", true}});
    QCOMPARE(m_status, 503);
    int calls = 0;
    m_api->setDesktopHandler([&](const QString &targetId, bool open) {
        ++calls;
        if (targetId != id || QThread::currentThread() != m_store->thread()) return false;
        return m_store->saveDesktopState(id, NoteColor::Green, other.geometry, 1, NoteLayer::Normal, open);
    });
    request("PUT", path, {{"open", 1}});
    QCOMPARE(m_status, 400);
    request("PUT", path, {{"open", true}, {"body", "x"}});
    QCOMPARE(m_status, 400);
    QCOMPARE(calls, 0);
    const auto opened = request("PUT", path, {{"open", true}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(opened.value("desktopOpen").toBool());
    QCOMPARE(opened.value("revision"), original.value("revision"));
    const auto closed = request("PUT", path, {{"open", false}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(calls, 2);
    QCOMPARE(closed, original);
    QVERIFY(!m_store->desktopNote(id).open);
    QVERIFY(m_store->desktopNote(id, other.deviceId).open);
    m_api->setDesktopHandler([](const QString &, bool) { return false; });
    request("PUT", path, {{"open", true}});
    QCOMPARE(m_status, 500);
    QVERIFY(m_store->setCompleted(id, true));
    request("PUT", path, {{"open", true}});
    QCOMPARE(m_status, 409);
}

void WebTaskApiTests::scheduleAndCompletion()
{
    const auto task = request("POST", tasks, {{"title", "x"}, {"allDayDate", "2028-02-29"}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(task.value("revision").toString(), QStringLiteral("1"));
    QCOMPARE(task.value("effectiveDate").toString(), QStringLiteral("2028-02-29"));
    const QString path = taskPath(task.value("id").toString());
    const double when = static_cast<double>(QDateTime(QDate(2028, 2, 29), QTime(17, 30), Qt::UTC).toMSecsSinceEpoch());
    request("PATCH", path, {{"revision", "1"}, {"dueAtUtcMs", when}});
    QCOMPARE(m_status, 400);
    const auto edited = request("PATCH", path, {{"revision", "1"}, {"allDayDate", QJsonValue()},
        {"dueAtUtcMs", when}, {"priority", 3}, {"tags", QJsonArray{QStringLiteral("每日")}},
        {"recurrence", "daily"}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(edited.value("effectiveDate").toString(), QStringLiteral("2028-03-01"));
    QCOMPARE(edited.value("priority").toInt(), 3);
    QCOMPARE(edited.value("tags").toArray().size(), 1);
    QVERIFY(edited.value("allDayDate").isNull());
    const auto done = request("PATCH", path, {{"revision", edited.value("revision")}, {"completed", true}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(done.value("completed").toBool());
    QCOMPARE(m_store->entities().size(), 2);
    request("PATCH", path, {{"revision", edited.value("revision")}, {"completed", false}});
    QCOMPARE(m_status, 409);
    QCOMPARE(m_store->entities().size(), 2);
    request("PATCH", path, {{"revision", done.value("revision")}, {"completed", false}});
    QCOMPARE(m_status, 200);
    QCOMPARE(m_store->entities().size(), 1);
    QVERIFY(!firstTask().value("completed").toBool());
}

void WebTaskApiTests::trashAndRestore()
{
    const QString id = m_store->createTask(QStringLiteral("已完成的任务"));
    QVERIFY(m_store->setCompleted(id, true));
    const auto original = firstTask();
    const auto trashed = request("PATCH", taskPath(id), {{"revision", original.value("revision")}, {"deleted", true}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(trashed.value("deleted").toBool());
    QCOMPARE(firstTask(), trashed);
    request("PATCH", taskPath(id), {{"revision", trashed.value("revision")}, {"title", "x"}});
    QCOMPARE(m_status, 409);
    request("PATCH", taskPath(id), {{"revision", original.value("revision")}, {"deleted", false}});
    QCOMPARE(m_status, 409);
    request("PATCH", taskPath(id), {{"revision", trashed.value("revision")}, {"deleted", false}});
    QCOMPARE(m_status, 200);
    QVERIFY(!m_store->entity(id).deleted);
    QVERIFY(m_store->entity(id).completed);
    QCOMPARE(m_store->entity(id).title, original.value("title").toString());
}

void WebTaskApiTests::listsAndSubtasks()
{
    const auto created = request("POST", lists, {{"name", QStringLiteral("工作")}}).value("list").toObject();
    QCOMPARE(m_status, 201);
    const QString listId = created.value("id").toString();
    const QString path = lists + QLatin1Char('/') + listId;
    const auto parent = request("POST", tasks, {{"title", "parent"}, {"listId", listId}, {"allDayDate", "2026-11-30"}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto child = request("POST", tasks, {{"title", "child"}, {"parentId", parent.value("id")}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(child.value("parentId"), parent.value("id"));
    QCOMPARE(child.value("listId").toString(), listId);
    QCOMPARE(child.value("allDayDate"), parent.value("allDayDate"));
    const auto renamed = request("PATCH", path, {{"revision", created.value("revision")}, {"name", "new"}})
        .value("list").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(renamed.value("name").toString(), QStringLiteral("new"));
    request("PATCH", path, {{"revision", created.value("revision")}, {"archived", true}});
    QCOMPARE(m_status, 409);
    request("PATCH", path, {{"revision", renamed.value("revision")}, {"archived", true}});
    QCOMPARE(m_status, 200);
    QVERIFY(m_store->isListArchived(listId));
    request("PATCH", taskPath(child.value("id").toString()), {{"revision", child.value("revision")}, {"deleted", true}});
    QCOMPARE(m_status, 409);
    QVERIFY(!m_store->entity(child.value("id").toString()).deleted);
    request("POST", tasks, {{"listId", listId}, {"title", "x"}});
    QCOMPARE(m_status, 409);
    request("PATCH", lists + QLatin1Char('/') + m_store->inboxListId(), {{"revision", "1"}, {"archived", true}});
    QCOMPARE(m_status, 400);
    const auto notes = request("POST", lists, {{"name", "notes"}, {"kind", "note"}}).value("list").toObject();
    const auto note = request("POST", tasks, {{"title", "x"}, {"listId", notes.value("id")}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(note.value("kind").toString(), QStringLiteral("note"));
    request("PATCH", taskPath(note.value("id").toString()), {{"revision", note.value("revision")}, {"completed", true}});
    QCOMPARE(m_status, 400);
}

void WebTaskApiTests::settingsCommands()
{
    const QString path = QStringLiteral("/api/v1/settings");
    request("GET", path);
    QCOMPARE(m_status, 503);
    request("POST", path);
    QCOMPARE(m_status, 405);
    for (const auto &body : {QJsonObject{{"autostart", 1}}, QJsonObject{{"autostart", true}, {"extra", 1}}}) {
        request("PUT", path, body);
        QCOMPARE(m_status, 400);
    }
    bool installed = false;
    int calls = 0;
    m_api->setSettingsHandler([&](const QByteArray &method, const QJsonObject &body, int *status) -> QJsonObject {
        ++calls;
        if (QThread::currentThread() != m_store->thread()) {
            *status = 500;
            return QJsonObject{{"error", "wrong thread"}};
        }
        if (method == "PUT") installed = body.value("autostart").toBool();
        *status = 200;
        const QJsonObject settings{{"autostart", installed}, {"autostartWritable", true}};
        return QJsonObject{{"settings", settings}};
    });
    const auto initial = request("GET", path).value("settings").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(!initial.value("autostart").toBool(true));
    QVERIFY(initial.value("autostartWritable").toBool());
    const auto enabled = request("PUT", path, {{"autostart", true}}).value("settings").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(enabled.value("autostart").toBool());
    QVERIFY(installed);
    QCOMPARE(calls, 2);
    request("PUT", path + QStringLiteral("/autostart"), {{"autostart", false}});
    QCOMPARE(m_status, 404);
    QCOMPARE(calls, 2);
}

void WebTaskApiTests::dropSortsAtomically()
{
    const QString listId = m_store->createList(QStringLiteral("拖动清单"));
    const QString otherList = m_store->createList(QStringLiteral("其他清单"));
    const QString a = m_store->createTask(QStringLiteral("甲"), listId);
    const QString b = m_store->createTask(QStringLiteral("乙"), listId);
    const QString c = m_store->createTask(QStringLiteral("丙"), listId);
    const QString foreign = m_store->createTask(QStringLiteral("外部"), otherList);
    const QString path = taskPath(a) + QStringLiteral("/drop");
    request("GET", path);
    QCOMPARE(m_status, 405);
    request("POST", path, {});
    QCOMPARE(m_status, 400);
    request("POST", path, {{"orderedIds", QJsonArray{a}}, {"targetSection", "unknown"}});
    QCOMPARE(m_status, 400);
    const QJsonObject order{{"orderedIds", QJsonArray{b, a, c}}, {"targetSection", QStringLiteral("list:") + listId},
        {"targetDate", QJsonValue()}, {"adjustDate", false}, {"adjustPinned", false}};
    const auto result = request("POST", path, order);
    QCOMPARE(m_status, 200);
    QVERIFY(result.value("tasks").isArray());
    QCOMPARE(m_store->entity(b).sortOrder, 0);
    QCOMPARE(m_store->entity(a).sortOrder, 1);
    QCOMPARE(m_store->entity(c).sortOrder, 2);
    QVERIFY(m_store->load());
    QCOMPARE(m_store->entity(a).sortOrder, 1);
    const auto revisionBefore = m_store->entityRevisions();
    request("POST", path, {{"orderedIds", QJsonArray{a, foreign}}, {"targetSection", QStringLiteral("list:") + listId},
        {"adjustDate", false}, {"adjustPinned", false}});
    QCOMPARE(m_status, 409);
    QCOMPARE(m_store->entityRevisions(), revisionBefore);
    request("POST", path, {{"orderedIds", QJsonArray{b, c}}, {"targetSection", QStringLiteral("list:") + listId},
        {"adjustDate", false}, {"adjustPinned", false}});
    QCOMPARE(m_status, 409);
    QCOMPARE(m_store->entityRevisions(), revisionBefore);
}

void WebTaskApiTests::organizationCommands()
{
    const auto initial = request("GET", tasks);
    QVERIFY(initial.value("folders").isArray() && initial.value("sections").isArray());
    const auto folder = request("POST", QStringLiteral("/api/v1/folders"),
        {{"name", QStringLiteral("  项目  ")}, {"icon", QStringLiteral("📁")}}).value("folder").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(folder.value("name").toString(), QStringLiteral("项目"));
    const QString folderId = folder.value("id").toString();
    const auto renamedFolder = request("PATCH", QStringLiteral("/api/v1/folders/") + folderId,
        {{"revision", folder.value("revision")}, {"name", "工作"}}).value("folder").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(renamedFolder.value("name").toString(), QStringLiteral("工作"));
    const auto list = request("POST", lists, {{"name", "清单"}, {"folderId", folderId},
        {"icon", "🗂"}, {"color", "#A0b1C2"}}).value("list").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(list.value("folderId").toString(), folderId);
    QCOMPARE(list.value("color").toString(), QStringLiteral("#A0b1C2"));
    const QString listId = list.value("id").toString();
    const auto section = request("POST", QStringLiteral("/api/v1/sections"),
        {{"listId", listId}, {"name", "阶段一"}}).value("section").toObject();
    QCOMPARE(m_status, 201);
    const QString sectionId = section.value("id").toString();
    const auto task = request("POST", tasks, {{"title", "分区任务"}, {"listId", listId}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto assigned = request("PATCH", taskPath(task.value("id").toString()),
        {{"revision", task.value("revision")}, {"sectionId", sectionId}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(assigned.value("sectionId").toString(), sectionId);
    const auto renamedSection = request("PATCH", QStringLiteral("/api/v1/sections/") + sectionId,
        {{"revision", section.value("revision")}, {"name", "阶段二"}}).value("section").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(renamedSection.value("name").toString(), QStringLiteral("阶段二"));
    request("DELETE", QStringLiteral("/api/v1/sections/") + sectionId,
            {{"revision", renamedSection.value("revision")}});
    QCOMPARE(m_status, 200);
    QVERIFY(m_store->entity(task.value("id").toString()).sectionId.isEmpty());
    request("DELETE", QStringLiteral("/api/v1/folders/") + folderId, {{"revision", folder.value("revision")}});
    QCOMPARE(m_status, 409);
    const auto remaining = request("DELETE", QStringLiteral("/api/v1/folders/") + folderId,
        {{"revision", renamedFolder.value("revision")}});
    QCOMPARE(m_status, 200);
    QVERIFY(remaining.value("folders").toArray().isEmpty());
    QVERIFY(m_store->entity(task.value("id").toString()).id.size() > 0);
    for (const TaskList &row : m_store->lists()) if (row.id == listId) QVERIFY(row.folderId.isEmpty());
}

void WebTaskApiTests::reminderOwnershipAndDelivery()
{
    const QString id = m_store->createTask(QStringLiteral("检查提醒"));
    const QString path = taskPath(id) + QStringLiteral("/reminders");
    const auto when = QDateTime(QDate(2028, 3, 8), QTime(10, 0), Qt::UTC);
    const double ms = static_cast<double>(when.toMSecsSinceEpoch());
    for (const auto &invalid : QJsonArray{QJsonValue(), "123", 1.5, 1e18}) {
        request("POST", path, {{"triggerAtUtcMs", invalid}});
        QCOMPARE(m_status, 400);
    }
    const auto first = request("POST", path, {{"triggerAtUtcMs", ms}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(first.value("reminders").toArray().size(), 1);
    const auto reminder = first.value("reminders").toArray().first().toObject();
    const QString reminderId = reminder.value("id").toString();
    QVERIFY(isUuid(reminderId));
    QCOMPARE(reminder.value("triggerAtUtcMs").toDouble(), ms);
    QVERIFY(!reminder.value("delivered").toBool(true));
    request("POST", path, {{"triggerAtUtcMs", ms + 60000}});
    QCOMPARE(m_status, 201);
    QCOMPARE(m_store->reminders(id).size(), 2);
    const QString later = m_store->reminders(id).last().id;
    ReminderScheduler scheduler(m_store.get());
    QSignalSpy delivered(&scheduler, &ReminderScheduler::reminderTriggered);
    scheduler.checkDue(when);
    QCOMPARE(delivered.size(), 1);
    QCOMPARE(delivered.first().at(0).toString(), id);
    QCOMPARE(delivered.first().at(1).toString(), reminderId);
    const auto reminders = firstTask().value("reminders").toArray();
    QVERIFY(reminders.first().toObject().value("delivered").toBool());
    QVERIFY(!reminders.last().toObject().value("delivered").toBool(true));
    const QString otherId = m_store->createTask(QStringLiteral("别的任务"));
    request("DELETE", taskPath(otherId) + QStringLiteral("/reminders/") + later);
    QCOMPARE(m_status, 404);
    QCOMPARE(m_store->reminders(id).size(), 2);
    const auto removed = request("DELETE", path + QLatin1Char('/') + later).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(removed.value("reminders").toArray().size(), 1);
    QVERIFY(m_store->isReminderDelivered(reminderId));
    request("DELETE", path + QLatin1Char('/') + later);
    QCOMPARE(m_status, 404);
    scheduler.checkDue(when.addSecs(120));
    QCOMPARE(delivered.size(), 1);
    QVERIFY(m_store->setCompleted(id, true));
    request("POST", path, {{"triggerAtUtcMs", ms}});
    QCOMPARE(m_status, 409);
}

void WebTaskApiTests::checklistCommands()
{
    const QString id = m_store->createTask(QStringLiteral("核对订单"));
    const QString path = taskPath(id) + QStringLiteral("/checklist");
    const auto original = firstTask();
    QVERIFY(original.value("checklist").isArray());
    const auto oldRevision = original.value("revision");
    request("POST", path, {{"revision", oldRevision}, {"text", " "}});
    QCOMPARE(m_status, 400);
    request("POST", path, {{"revision", oldRevision}, {"text", "x"}, {"done", true}});
    QCOMPARE(m_status, 400);
    const auto added = request("POST", path, {{"revision", oldRevision}, {"text", QStringLiteral("  核对地址  ")}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(added, firstTask());
    QCOMPARE(added.value("checklist").toArray().size(), 1);
    const auto item = added.value("checklist").toArray().first().toObject();
    const QString itemId = item.value("id").toString();
    QVERIFY(isUuid(itemId));
    QCOMPARE(item.value("text").toString(), QStringLiteral("核对地址"));
    QVERIFY(!item.value("done").toBool(true));
    const QString rowPath = path + QLatin1Char('/') + itemId;
    const auto revision = added.value("revision");
    QVERIFY(revision != oldRevision);
    request("POST", path, {{"revision", oldRevision}, {"text", "duplicate"}});
    QCOMPARE(m_status, 409);
    request("PATCH", rowPath, {{"revision", oldRevision}, {"done", true}});
    QCOMPARE(m_status, 409);
    request("PATCH", rowPath, {{"revision", revision}, {"done", 1}});
    QCOMPARE(m_status, 400);
    request("POST", rowPath, {{"revision", revision}, {"text", "x"}});
    QCOMPARE(m_status, 405);
    const auto checked = request("PATCH", rowPath, {{"revision", revision}, {"done", true}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(checked.value("checklist").toArray().first().toObject().value("done").toBool());
    QVERIFY(!m_store->entity(id).completed);
    request("DELETE", rowPath);
    QCOMPARE(m_status, 400);
    request("DELETE", rowPath, {{"revision", revision}});
    QCOMPARE(m_status, 409);
    request("DELETE", rowPath, {{"revision", checked.value("revision")}, {"done", false}});
    QCOMPARE(m_status, 400);
    QCOMPARE(firstTask(), checked);
    const auto second = request("POST", path, {{"revision", checked.value("revision")}, {"text", "keep"}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto deleted = request("DELETE", rowPath, {{"revision", second.value("revision")}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(deleted, firstTask());
    QCOMPARE(m_store->entity(id).checklist.size(), 1);
    QCOMPARE(m_store->entity(id).checklist.first().text, QStringLiteral("keep"));
}

void WebTaskApiTests::checklistOwnershipAndState()
{
    const QString listId = m_store->createList(QStringLiteral("个人"));
    const QString note = m_store->createNote(QStringLiteral("笔记"), listId);
    const QString path = taskPath(note) + QStringLiteral("/checklist");
    const auto created = request("POST", path, {{"revision", "1"}, {"text", "x"}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString itemId = created.value("checklist").toArray().first().toObject().value("id").toString();
    QVERIFY(isUuid(itemId));
    const QString other = m_store->createTask(QStringLiteral("其他任务"));
    const QString wrongPath = taskPath(other) + QStringLiteral("/checklist/") + itemId;
    request("PATCH", wrongPath, {{"revision", "1"}, {"done", true}});
    QCOMPARE(m_status, 404);
    request("DELETE", wrongPath, {{"revision", "1"}});
    QCOMPARE(m_status, 404);
    QVERIFY(m_store->setListArchived(listId, true));
    request("DELETE", path + QLatin1Char('/') + itemId, {{"revision", created.value("revision")}});
    QCOMPARE(m_status, 409);
    QVERIFY(m_store->setListArchived(listId, false));
    QVERIFY(m_store->trashTask(note));
    const QString revision = QString::number(m_store->entityRevisions().value(note));
    request("PATCH", path + QLatin1Char('/') + itemId, {{"revision", revision}, {"done", true}});
    QCOMPARE(m_status, 409);
    request("POST", path, {{"revision", revision}, {"text", "bad"}});
    QCOMPARE(m_status, 409);
    QCOMPARE(m_store->entity(note).checklist.size(), 1);
    QVERIFY(!m_store->entity(note).checklist.first().done);
}

void WebTaskApiTests::abandonAndResume()
{
    const QString listId = m_store->createList(QStringLiteral("计划"));
    const QString id = m_store->createTask(QStringLiteral("日程"), listId);
    const QString path = taskPath(id);
    Entity task = m_store->entity(id);
    task.allDayDate = QDate(2028, 2, 29);
    task.recurrence = QStringLiteral("daily");
    QVERIFY(m_store->saveTask(task));
    QVERIFY(m_store->saveDesktopState(id, NoteColor::Green, QRect(10, 20, 350, 380), 1, NoteLayer::Normal));
    const auto original = firstTask();
    const auto revision = original.value("revision");
    request("PATCH", path, {{"revision", revision}, {"abandoned", "true"}});
    QCOMPARE(m_status, 400);
    request("PATCH", path, {{"revision", revision}, {"abandoned", true}, {"title", "x"}});
    QCOMPARE(m_status, 400);
    QVERIFY(m_store->setListArchived(listId, true));
    request("PATCH", path, {{"revision", revision}, {"abandoned", true}});
    QCOMPARE(m_status, 409);
    QVERIFY(m_store->setListArchived(listId, false));
    const auto abandoned = request("PATCH", path, {{"revision", revision}, {"abandoned", true}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(abandoned.value("status").toString(), QStringLiteral("abandoned"));
    QVERIFY(abandoned.value("abandoned").toBool());
    QVERIFY(!abandoned.value("completed").toBool());
    QVERIFY(!abandoned.value("desktopOpen").toBool());
    QVERIFY(m_store->entity(id).abandonedAt.isValid());
    QCOMPARE(m_store->entities().size(), 1);
    request("PATCH", path, {{"revision", revision}, {"abandoned", false}});
    QCOMPARE(m_status, 409);
    const auto active = request("PATCH", path, {{"revision", abandoned.value("revision")}, {"abandoned", false}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(active.value("status").toString(), QStringLiteral("active"));
    QVERIFY(!active.value("abandoned").toBool(true));
    QVERIFY(active.value("desktopOpen").toBool());
    QVERIFY(!m_store->entity(id).abandonedAt.isValid());
    QCOMPARE(m_store->entity(id).title, task.title);
    QVERIFY(m_store->setCompleted(id, true));
    const auto completedRevision = QString::number(m_store->entityRevisions().value(id));
    request("PATCH", path, {{"revision", completedRevision}, {"abandoned", false}});
    QCOMPARE(m_status, 409);
    QVERIFY(m_store->entity(id).completed);
    QCOMPARE(m_store->entities().size(), 2);
    const QString note = m_store->createNote(QStringLiteral("笔记"));
    request("PATCH", taskPath(note), {{"revision", "1"}, {"abandoned", true}});
    QCOMPARE(m_status, 400);
    QVERIFY(m_store->trashTask(id));
    const auto trashedRevision = QString::number(m_store->entityRevisions().value(id));
    request("PATCH", path, {{"revision", trashedRevision}, {"abandoned", true}});
    QCOMPARE(m_status, 409);
}

QTEST_GUILESS_MAIN(WebTaskApiTests)
#include "tst_webtaskapi.moc"
