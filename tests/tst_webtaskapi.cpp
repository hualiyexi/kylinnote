#include "app/ReminderScheduler.h"
#include "app/TaskStore.h"
#include "app/TextStatistics.h"
#include "app/WebTaskApi.h"
#include "db/Database.h"
#include "domain/FilterSpec.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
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
QVariant scalar(const QString &sql)
{
    QSqlQuery query(Database::instance().connection());
    return query.exec(sql) && query.next() ? query.value(0) : QVariant();
}
}

class WebTaskApiTests : public QObject
{
    Q_OBJECT
private slots:
    void init();
    void cleanup();
    void snapshotAndCreation();
    void creationAcceptsCompleteSchedule();
    void creationAcceptsReminderArray();
    void allDayRangeSchedule();
    void duplicateCommand();
    void convertCommand();
    void editsMergeIntoCurrentTask();
    void revisionIsLosslessAndCheckedTwice();
    void invalidRequestsAreAtomic();
    void desktopIsDeviceLocal();
    void scheduleAndCompletion();
    void postponeCommand();
    void trashAndRestore();
    void listsAndSubtasks();
    void settingsCommands();
    void dropSortsAtomically();
    void organizationCommands();
    void moveAndDeletionCommands();
    void textStatisticsMatchDetailPopup();
    void clearScheduleRemovesOnlyPrimaryReminder();
    void patchRewritesCompleteRemindersWithSchedule();
    void patchReminderDraftValidationAndConflicts();
    void recurrenceApiContractsAndUnknownYears();
    void reminderOwnershipAndDelivery();
    void checklistCommands();
    void checklistOwnershipAndState();
    void abandonAndResume();
    void listPinnedAndDuplicateCommands();
    void filterCrudContracts();
    void attachmentUploadAndSnapshot();
    void attachmentUploadValidation();
    void attachmentOpenCommand();

private:
    QJsonObject request(const QByteArray &method, const QString &path, const QJsonObject &body = {})
    {
        m_status = 0;
        return m_api->handle(method, path, body, &m_status);
    }
    QJsonObject uploadAt(const QString &path, const QByteArray &body, const QByteArray &encodedFileName,
                         const QByteArray &revision)
    {
        m_status = 0;
        return m_api->handleUpload(path, body, encodedFileName, revision, &m_status);
    }
    QJsonObject upload(const QString &taskId, const QByteArray &body, const QByteArray &encodedFileName,
                       const QByteArray &revision)
    {
        return uploadAt(taskPath(taskId) + QStringLiteral("/attachments"), body, encodedFileName, revision);
    }
    QJsonObject uploadName(const QString &taskId, const QByteArray &body, const QString &name,
                           const QString &revision)
    {
        return upload(taskId, body, name.toUtf8().toBase64(), revision.toUtf8());
    }
    int attachmentFileCount() const
    {
        return QDir(m_dir->filePath(QStringLiteral("attachments"))).entryList(QDir::Files).size();
    }
    QJsonObject firstTask()
    {
        return request("GET", tasks).value("tasks").toArray().at(0).toObject();
    }
    // 关闭并重新打开同一个数据库文件，验证结果不只在当前 Store 的内存快照里。
    void reopen()
    {
        m_api.reset();
        m_store.reset();
        Database::instance().close();
        QString error;
        QVERIFY2(Database::instance().openAt(m_dir->filePath(QStringLiteral("test.db")), &error), qPrintable(error));
        m_store.reset(new TaskStore(Database::instance().connection()));
        QVERIFY2(m_store->load(&error), qPrintable(error));
        m_api.reset(new WebTaskApi(m_store.get()));
    }
    QJsonObject snapshotTask(const QString &id)
    {
        for (const QJsonValue &value : request("GET", tasks).value("tasks").toArray())
            if (value.toObject().value("id").toString() == id) return value.toObject();
        return QJsonObject();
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

void WebTaskApiTests::creationAcceptsCompleteSchedule()
{
    const auto start = QDateTime(QDate(2028, 3, 8), QTime(9, 0), Qt::UTC);
    const auto due = start.addSecs(3600);
    const auto reminder = start.addSecs(-900);
    const auto task = request("POST", tasks, {{"title", "完整日程"},
        {"startAtUtcMs", double(start.toMSecsSinceEpoch())}, {"dueAtUtcMs", double(due.toMSecsSinceEpoch())},
        {"reminderAtUtcMs", double(reminder.toMSecsSinceEpoch())}, {"recurrence", "weekly"}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(task.value("startAtUtcMs").toDouble(), double(start.toMSecsSinceEpoch()));
    QCOMPARE(task.value("dueAtUtcMs").toDouble(), double(due.toMSecsSinceEpoch()));
    QCOMPARE(task.value("recurrence").toString(), QStringLiteral("weekly"));
    QCOMPARE(task.value("reminders").toArray().size(), 1);
    QCOMPARE(task.value("reminders").toArray().first().toObject().value("triggerAtUtcMs").toDouble(),
             double(reminder.toMSecsSinceEpoch()));
    QVERIFY(m_store->load());
    const Entity saved = m_store->entity(task.value("id").toString());
    QCOMPARE(saved.startAt, start);
    QCOMPARE(saved.dueAt, due);
    QCOMPARE(saved.reminderAt, reminder);
    const int count = m_store->entities().size();
    const QList<QJsonObject> invalid = {
        {{"title", "冲突"}, {"allDayDate", "2028-03-08"}, {"dueAtUtcMs", double(due.toMSecsSinceEpoch())}},
        {{"title", "提醒"}, {"reminderAtUtcMs", 1.5}},
        {{"title", "重复"}, {"recurrence", "daily"}},
        {{"title", "类型"}, {"kind", "invalid"}},
        {{"title", "笔记日程"}, {"kind", "note"}, {"allDayDate", "2028-03-08"}},
    };
    for (const auto &body : invalid) {
        request("POST", tasks, body);
        QCOMPARE(m_status, 400);
    }
    const QString notes = m_store->createList(QStringLiteral("混合清单"), QString(), EntityKind::Note);
    const auto mixed = request("POST", tasks, {{"title", "任务"}, {"kind", "task"}, {"listId", notes},
        {"reminderAtUtcMs", double(reminder.toMSecsSinceEpoch())}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(mixed.value("kind").toString(), QStringLiteral("task"));
    request("POST", tasks, {{"title", "提醒"}, {"kind", "note"}, {"listId", notes},
        {"reminderAtUtcMs", double(reminder.toMSecsSinceEpoch())}});
    QCOMPARE(m_status, 400);
    QCOMPARE(m_store->entities().size(), count + 1);
}

void WebTaskApiTests::creationAcceptsReminderArray()
{
    const auto due = QDateTime(QDate(2028, 3, 8), QTime(9, 0), Qt::UTC);
    const auto hourBefore = due.addSecs(-3600);
    const auto dayBefore = due.addDays(-1);
    const double hourMs = static_cast<double>(hourBefore.toMSecsSinceEpoch());
    const double dayMs = static_cast<double>(dayBefore.toMSecsSinceEpoch());
    // 直接数数据库行：实体、提醒、事件日志各自的变化次数一目了然。
    const auto dbCounts = [] {
        QVector<int> counts;
        QSqlQuery query(Database::instance().connection());
        if (query.exec(QStringLiteral("SELECT (SELECT COUNT(*) FROM entities),(SELECT COUNT(*) FROM reminders),"
                                      "(SELECT COUNT(*) FROM entity_events)")))
            while (query.next()) for (int i = 0; i < 3; ++i) counts.append(query.value(i).toInt());
        return counts;
    };
    QCOMPARE(dbCounts().size(), 3);
    QCOMPARE(dbCounts().mid(0, 2), (QVector<int>{0, 0}));
    // 一次提交两条提醒：按提交顺序保留（不按时刻排序），门面取最早一条。
    const auto task = request("POST", tasks, {{"title", "多条提醒"},
        {"dueAtUtcMs", static_cast<double>(due.toMSecsSinceEpoch())},
        {"reminders", QJsonArray{hourMs, dayMs}}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString id = task.value("id").toString();
    const auto created = snapshotTask(id).value("reminders").toArray();
    QCOMPARE(created.size(), 2);
    const auto first = created.at(0).toObject(), second = created.at(1).toObject();
    QVERIFY(isUuid(first.value("id").toString()) && isUuid(second.value("id").toString()));
    QVERIFY(first.value("id").toString() != second.value("id").toString());
    QCOMPARE(first.value("triggerAtUtcMs").toDouble(), hourMs);
    QCOMPARE(second.value("triggerAtUtcMs").toDouble(), dayMs);
    QVERIFY(!first.value("delivered").toBool(true) && !second.value("delivered").toBool(true));
    const Entity saved = m_store->entity(id);
    QCOMPARE(saved.reminders.size(), 2);
    QCOMPARE(saved.reminders.at(0).sortOrder, 0);
    QCOMPARE(saved.reminders.at(1).sortOrder, 1);
    QCOMPARE(saved.reminders.at(1).triggerAt, dayBefore);
    QCOMPARE(saved.reminderAt, dayBefore);
    QCOMPARE(dbCounts().mid(0, 2), (QVector<int>{1, 2}));
    // 重开数据库后两条都还在，id 与时刻不变，证明已经落盘而不只在内存快照里。
    reopen();
    const Entity reloaded = m_store->entity(id);
    QCOMPARE(reloaded.reminders.size(), 2);
    QCOMPARE(reloaded.reminders.at(0).id, first.value("id").toString());
    QCOMPARE(reloaded.reminders.at(1).id, second.value("id").toString());
    QCOMPARE(reloaded.reminders.at(0).triggerAt, hourBefore);
    QCOMPARE(reloaded.reminders.at(1).triggerAt, dayBefore);
    QCOMPARE(reloaded.reminderAt, dayBefore);
    QCOMPARE(snapshotTask(id).value("reminders").toArray(), created);
    // 与逐条新增接口一致：同一时刻出现两次就建两条，不静默去重。
    const auto twins = request("POST", tasks, {{"title", "同时提醒"}, {"reminders", QJsonArray{hourMs, hourMs}}})
        .value("task").toObject().value("reminders").toArray();
    QCOMPARE(m_status, 201);
    QCOMPARE(twins.size(), 2);
    QVERIFY(twins.at(0).toObject().value("id").toString() != twins.at(1).toObject().value("id").toString());
    // Store 自身也整单拒绝：数组里夹一条无效时刻，实体与其余提醒都不写入。
    QVERIFY(m_store->createTask(QStringLiteral("无效提醒"), QString(), QString(), QString(), QDate(), QDateTime(), QDateTime(),
                                QDateTime(), QString(), QDate(), QVector<QDateTime>{hourBefore, QDateTime()}).isEmpty());
    QVERIFY(!m_store->lastError().isEmpty());
    QCOMPARE(dbCounts().mid(0, 2), (QVector<int>{2, 4}));
    // 空数组 = 没有提醒。
    const auto none = request("POST", tasks, {{"title", "无提醒"}, {"reminders", QJsonArray()}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QVERIFY(none.value("reminders").toArray().isEmpty());
    QVERIFY(!m_store->entity(none.value("id").toString()).reminderAt.isValid());
    const int entities = m_store->entities().size();
    const auto before = dbCounts();
    const QList<QJsonObject> invalid = {
        {{"title", "x"}, {"reminders", 5}},
        {{"title", "x"}, {"reminders", "1700000000000"}},
        {{"title", "x"}, {"reminders", QJsonValue()}},
        {{"title", "x"}, {"reminders", QJsonObject{{"triggerAtUtcMs", hourMs}}}},
        {{"title", "x"}, {"reminders", QJsonArray{QJsonValue()}}},
        {{"title", "x"}, {"reminders", QJsonArray{"1700000000000"}}},
        {{"title", "x"}, {"reminders", QJsonArray{1.5}}},
        {{"title", "x"}, {"reminders", QJsonArray{1e15}}},
        {{"title", "x"}, {"reminders", QJsonArray{1e18}}},
        {{"title", "x"}, {"reminders", QJsonArray{true}}},
        {{"title", "x"}, {"reminders", QJsonArray{QJsonArray{hourMs}}}},
        {{"title", "x"}, {"reminders", QJsonArray{QJsonObject()}}},
        {{"title", "x"}, {"reminders", QJsonArray{hourMs, 1.5}}},
        {{"title", "x"}, {"reminderAtUtcMs", hourMs}, {"reminders", QJsonArray{dayMs}}},
        {{"title", "x"}, {"kind", "note"}, {"reminders", QJsonArray{hourMs}}},
        {{"title", "x"}, {"kind", "note"}, {"reminders", QJsonArray()}},
        {{"title", "x"}, {"parentId", newUuid()}, {"reminders", QJsonArray{hourMs}}},
    };
    for (const auto &body : invalid) {
        const auto result = request("POST", tasks, body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    // 非法数组零写入：实体、提醒、事件日志的行数与提交前完全一致。
    QCOMPARE(m_store->entities().size(), entities);
    QCOMPARE(dbCounts(), before);
}

void WebTaskApiTests::allDayRangeSchedule()
{
    // 新建：可选的 ISO 日期或 null，按开始日期归入时间视图。
    const auto created = request("POST", tasks, {{"title", "范围"}, {"allDayDate", "2028-02-27"},
        {"allDayEndDate", "2028-03-01"}, {"recurrence", "daily"}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(created.value("allDayDate").toString(), QStringLiteral("2028-02-27"));
    QCOMPARE(created.value("allDayEndDate").toString(), QStringLiteral("2028-03-01"));
    QCOMPARE(created.value("effectiveDate").toString(), QStringLiteral("2028-02-27"));
    QVERIFY(created.value("startAtUtcMs").isNull() && created.value("dueAtUtcMs").isNull());
    QCOMPARE(firstTask(), created);
    const auto single = request("POST", tasks, {{"title", "单日"}, {"allDayDate", "2028-02-27"},
        {"allDayEndDate", QJsonValue()}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QVERIFY(single.value("allDayEndDate").isNull());
    QVERIFY(!m_store->entity(single.value("id").toString()).allDayEndDate.isValid());
    const int count = m_store->entities().size();
    const QList<QJsonObject> invalid = {
        {{"title", "无开始"}, {"allDayEndDate", "2028-03-01"}},
        {{"title", "早于开始"}, {"allDayDate", "2028-03-02"}, {"allDayEndDate", "2028-03-01"}},
        {{"title", "与时刻并存"}, {"allDayDate", "2028-03-01"}, {"allDayEndDate", "2028-03-02"}, {"dueAtUtcMs", 1e12}},
        {{"title", "数字"}, {"allDayDate", "2028-03-01"}, {"allDayEndDate", 20280302}},
        {{"title", "布尔"}, {"allDayDate", "2028-03-01"}, {"allDayEndDate", true}},
        {{"title", "数组"}, {"allDayDate", "2028-03-01"}, {"allDayEndDate", QJsonArray{"2028-03-02"}}},
        {{"title", "不存在的一天"}, {"allDayDate", "2028-02-27"}, {"allDayEndDate", "2028-02-30"}},
        {{"title", "非规范写法"}, {"allDayDate", "2028-02-27"}, {"allDayEndDate", "2028-3-2"}},
        {{"title", "笔记"}, {"kind", "note"}, {"allDayDate", "2028-02-27"}, {"allDayEndDate", "2028-03-01"}}
    };
    for (const QJsonObject &body : invalid) {
        const auto result = request("POST", tasks, body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    QCOMPARE(m_store->entities().size(), count);

    // 编辑：只改动请求里出现的字段，规则针对合并后的当前任务判断。
    const QString rangeId = created.value("id").toString(), singleId = single.value("id").toString();
    const QString rangePath = taskPath(rangeId), singlePath = taskPath(singleId);
    const auto revisions = m_store->entityRevisions();
    const QList<QJsonObject> badEdits = {
        {{"revision", "1"}, {"allDayDate", QJsonValue()}},                   // 只清开始会留下没有开始的结束
        {{"revision", "1"}, {"allDayDate", "2028-03-05"}},                    // 新开始晚于现有结束
        {{"revision", "1"}, {"allDayEndDate", "2028-02-26"}},                 // 结束早于开始
        {{"revision", "1"}, {"allDayEndDate", 20280301}},
        {{"revision", "1"}, {"allDayEndDate", false}},
        {{"revision", "1"}, {"allDayEndDate", QJsonArray{}}, {"title", "x"}},
        {{"revision", "1"}, {"allDayEndDate", "2028-02-30"}},
        {{"revision", "1"}, {"allDayEndDate", "2028-03-01"}, {"startAtUtcMs", 1e12}},
        {{"revision", "1"}, {"allDayEnd", "2028-03-01"}}
    };
    for (const QJsonObject &body : badEdits) {
        const auto result = request("PATCH", rangePath, body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    QCOMPARE(m_store->entityRevisions(), revisions);
    QCOMPARE(m_store->entity(rangeId).title, QStringLiteral("范围"));
    const QString undated = m_store->createTask(QStringLiteral("无日期"));
    request("PATCH", taskPath(undated), {{"revision", "1"}, {"allDayEndDate", "2028-03-01"}});
    QCOMPARE(m_status, 400);                                                  // 没有开始日期就不能有结束日期
    const auto extended = request("PATCH", rangePath, {{"revision", "1"}, {"allDayEndDate", "2028-03-03"}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(extended.value("allDayDate").toString(), QStringLiteral("2028-02-27"));
    QCOMPARE(extended.value("allDayEndDate").toString(), QStringLiteral("2028-03-03"));
    QCOMPARE(extended.value("effectiveDate").toString(), QStringLiteral("2028-02-27"));
    const auto sameDay = request("PATCH", rangePath, {{"revision", extended.value("revision")},
        {"allDayEndDate", "2028-02-27"}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(sameDay.value("allDayEndDate").toString(), QStringLiteral("2028-02-27"));   // 等于开始合法
    request("PATCH", rangePath, {{"revision", sameDay.value("revision")}, {"allDayDate", "2028-03-05"},
        {"allDayEndDate", "2028-03-04"}});
    QCOMPARE(m_status, 400);
    const auto clearedEnd = request("PATCH", rangePath, {{"revision", sameDay.value("revision")},
        {"allDayEndDate", QJsonValue()}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(clearedEnd.value("allDayEndDate").isNull());
    QCOMPARE(clearedEnd.value("allDayDate").toString(), QStringLiteral("2028-02-27"));
    QVERIFY(m_store->load());
    QVERIFY(!m_store->entity(rangeId).allDayEndDate.isValid());
    // 只改标题不会碰结束日期；清空日程时开始与结束一起清。
    const auto withEnd = request("PATCH", singlePath, {{"revision", "1"}, {"allDayEndDate", "2028-03-01"}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    const auto renamed = request("PATCH", singlePath, {{"revision", withEnd.value("revision")}, {"title", "改名"}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(renamed.value("allDayEndDate").toString(), QStringLiteral("2028-03-01"));
    const auto clearedAll = request("PATCH", singlePath, {{"revision", renamed.value("revision")},
        {"allDayDate", QJsonValue()}, {"allDayEndDate", QJsonValue()}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(clearedAll.value("allDayDate").isNull() && clearedAll.value("allDayEndDate").isNull());
    // 关闭重开数据库后仍然在。
    const auto restored = request("PATCH", rangePath, {{"revision", clearedEnd.value("revision")}, {"allDayDate", "2028-02-27"},
        {"allDayEndDate", "2028-03-01"}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    reopen();
    QCOMPARE(snapshotTask(rangeId), restored);
    QCOMPARE(snapshotTask(singleId), clearedAll);
    QCOMPARE(m_store->entity(rangeId).allDayEndDate, QDate(2028, 3, 1));

    // 完成每日重复：下一实例整体平移一天，仍是 4 天。
    const int beforeCompletion = m_store->entities().size();
    const auto done = request("PATCH", rangePath, {{"revision", restored.value("revision")}, {"completed", true}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(done.value("completed").toBool());
    QCOMPARE(m_store->entities().size(), beforeCompletion + 1);
    QString nextId;
    for (const Entity &entity : m_store->entities())
        if (entity.id != rangeId && !entity.recurrenceSeriesId.isEmpty()) nextId = entity.id;
    QVERIFY(isUuid(nextId));
    QCOMPARE(m_store->entity(nextId).allDayDate, QDate(2028, 2, 28));
    QCOMPARE(m_store->entity(nextId).allDayEndDate, QDate(2028, 3, 2));
    const auto next = snapshotTask(nextId);
    QCOMPARE(next.value("allDayDate").toString(), QStringLiteral("2028-02-28"));
    QCOMPARE(next.value("allDayEndDate").toString(), QStringLiteral("2028-03-02"));
    QVERIFY(!next.value("completed").toBool());

    // 拖放、顺延和子任务继承都保持范围天数。
    const QDate today = toAppTime(appNow()).date();
    QVERIFY(today.isValid());
    const auto findIn = [](const QJsonObject &result, const QString &id) {
        for (const QJsonValue &value : result.value("tasks").toArray())
            if (value.toObject().value("id").toString() == id) return value.toObject();
        return QJsonObject();
    };
    const auto dropped = request("POST", tasks, {{"title", "拖放"}, {"allDayDate", today.toString(Qt::ISODate)},
        {"allDayEndDate", today.addDays(1).toString(Qt::ISODate)}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString dropId = dropped.value("id").toString();
    const auto afterDrop = findIn(request("POST", taskPath(dropId) + QStringLiteral("/drop"),
        {{"orderedIds", QJsonArray{dropId}}, {"targetSection", "next7days"},
         {"targetDate", today.addDays(2).toString(Qt::ISODate)}}), dropId);
    QCOMPARE(m_status, 200);
    QCOMPARE(afterDrop.value("allDayDate").toString(), today.addDays(2).toString(Qt::ISODate));
    QCOMPARE(afterDrop.value("allDayEndDate").toString(), today.addDays(3).toString(Qt::ISODate));
    const auto postponed = request("POST", tasks, {{"title", "顺延"}, {"allDayDate", today.addDays(-5).toString(Qt::ISODate)},
        {"allDayEndDate", today.addDays(-3).toString(Qt::ISODate)}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString postponeId = postponed.value("id").toString();
    const auto afterPostpone = findIn(request("POST", QStringLiteral("/api/v1/postpone"),
        {{"ids", QJsonArray{postponeId}}}), postponeId);
    QCOMPARE(m_status, 200);
    QCOMPARE(afterPostpone.value("allDayDate").toString(), today.toString(Qt::ISODate));
    QCOMPARE(afterPostpone.value("allDayEndDate").toString(), today.addDays(2).toString(Qt::ISODate));
    const auto child = request("POST", tasks, {{"title", "子任务"}, {"parentId", dropId}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(child.value("allDayDate"), afterDrop.value("allDayDate"));
    QCOMPARE(child.value("allDayEndDate"), afterDrop.value("allDayEndDate"));
    request("POST", tasks, {{"title", "x"}, {"parentId", dropId}, {"allDayEndDate", "2028-03-01"}});
    QCOMPARE(m_status, 400);                                                  // 子任务的日期由父任务决定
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
    request("POST", path);
    QCOMPARE(m_status, 405);
    request("DELETE", path);
    QCOMPARE(m_status, 409);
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

void WebTaskApiTests::postponeCommand()
{
    const QString overdue = m_store->createTask(QStringLiteral("昨天"));
    const QString future = m_store->createTask(QStringLiteral("明天"));
    Entity old = m_store->entity(overdue); old.allDayDate = QDate(2000, 1, 1);
    Entity next = m_store->entity(future); next.allDayDate = QDate(2999, 1, 1);
    QVERIFY(m_store->saveTask(old) && m_store->saveTask(next));
    const QString path = QStringLiteral("/api/v1/postpone");
    request("GET", path);
    QCOMPARE(m_status, 405);
    for (const auto &body : {QJsonObject{}, QJsonObject{{"ids", QJsonArray{overdue, overdue}}},
                             QJsonObject{{"ids", QJsonArray{"bad"}}}}) {
        request("POST", path, body);
        QCOMPARE(m_status, 400);
    }
    request("POST", path, {{"ids", QJsonArray{overdue, newUuid()}}});
    QCOMPARE(m_status, 409);
    QCOMPARE(m_store->entity(overdue).allDayDate, QDate(2000, 1, 1));
    const auto result = request("POST", path, {{"ids", QJsonArray{overdue, future}}});
    QCOMPARE(m_status, 200);
    QVERIFY(result.value("tasks").isArray());
    QCOMPARE(m_store->entity(overdue).allDayDate, toAppTime(appNow()).date());
    QCOMPARE(m_store->entity(future).allDayDate, QDate(2999, 1, 1));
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
    request("POST", lists, {{"name", "notes"}, {"kind", "note"}});
    QCOMPARE(m_status, 400);
    const auto mixedTask = request("POST", tasks, {{"title", "混合任务"}, {"kind", "task"},
        {"listId", m_store->inboxListId()}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto note = request("POST", tasks, {{"title", "混合笔记"}, {"kind", "note"},
        {"listId", m_store->inboxListId()}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(note.value("kind").toString(), QStringLiteral("note"));
    QCOMPARE(note.value("listId"), mixedTask.value("listId"));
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
    for (const auto &body : {QJsonObject{{"autostart", 1}}, QJsonObject{{"autostart", true}, {"extra", 1}},
                             QJsonObject{{"showCompleted", 1}}, QJsonObject{{"calendarWeeks", true}},
                             QJsonObject{{"calendarWeeks", 3}}, QJsonObject{{"calendarWeeks", 7}},
                             QJsonObject{{"calendarWeeks", 4.5}}, QJsonObject{}}) {
        request("PUT", path, body);
        QCOMPARE(m_status, 400);
    }
    bool installed = false;
    bool completed = false;
    int weeks = 5;
    int calls = 0;
    m_api->setSettingsHandler([&](const QByteArray &method, const QJsonObject &body, int *status) -> QJsonObject {
        ++calls;
        if (QThread::currentThread() != m_store->thread()) {
            *status = 500;
            return QJsonObject{{"error", "wrong thread"}};
        }
        if (method == "PUT") {
            if (body.contains("autostart")) installed = body.value("autostart").toBool();
            if (body.contains("showCompleted")) completed = body.value("showCompleted").toBool();
            if (body.contains("calendarWeeks")) weeks = body.value("calendarWeeks").toInt();
        }
        *status = 200;
        const QJsonObject settings{{"autostart", installed}, {"autostartWritable", true},
            {"showCompleted", completed}, {"showDetails", false}, {"sidebarHidden", false}, {"calendarWeeks", weeks}};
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
    const auto display = request("PUT", path, {{"showCompleted", true}}).value("settings").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(display.value("showCompleted").toBool());
    QVERIFY(display.value("autostart").toBool());
    QCOMPARE(calls, 3);
    const auto calendar = request("PUT", path, {{"calendarWeeks", 6}}).value("settings").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(calendar.value("calendarWeeks").toInt(), 6);
    QCOMPARE(weeks, 6);
    QCOMPARE(calls, 4);
    request("PUT", path + QStringLiteral("/autostart"), {{"autostart", false}});
    QCOMPARE(m_status, 404);
    QCOMPARE(calls, 4);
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

void WebTaskApiTests::moveAndDeletionCommands()
{
    const QString sourceList = m_store->createList(QStringLiteral("来源"));
    const QString targetList = m_store->createList(QStringLiteral("目标"));
    const QString section = m_store->createSection(sourceList, QStringLiteral("阶段"));
    const QString id = m_store->createTask(QStringLiteral("移动任务"), sourceList, section);
    const auto current = firstTask();
    request("DELETE", taskPath(id), {{"revision", current.value("revision")}});
    QCOMPARE(m_status, 409);
    const auto moved = request("PATCH", taskPath(id), {{"revision", current.value("revision")},
        {"listId", targetList}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(moved.value("listId").toString(), targetList);
    QVERIFY(moved.value("sectionId").isNull());
    const auto note = request("POST", tasks, {{"title", "混合笔记"}, {"kind", "note"}, {"listId", sourceList}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto movedNote = request("PATCH", taskPath(note.value("id").toString()),
        {{"revision", note.value("revision")}, {"listId", targetList}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(movedNote.value("kind").toString(), QStringLiteral("note"));
    QCOMPARE(movedNote.value("listId").toString(), targetList);
    request("PATCH", taskPath(id), {{"revision", moved.value("revision")},
        {"listId", sourceList}, {"sectionId", section}});
    QCOMPARE(m_status, 400);
    QCOMPARE(m_store->entity(id).listId, targetList);
    request("DELETE", lists + QLatin1Char('/') + targetList, {{"revision", "1"}});
    QCOMPARE(m_status, 200);
    QVERIFY(m_store->entity(id).deleted);
    request("DELETE", lists + QLatin1Char('/') + m_store->inboxListId(), {{"revision", "1"}});
    QCOMPARE(m_status, 400);
    const auto trashed = firstTask();
    const auto remaining = request("DELETE", taskPath(id), {{"revision", trashed.value("revision")}});
    QCOMPARE(m_status, 200);
    QVERIFY(m_store->entity(id).id.isEmpty());
    QVERIFY(remaining.value("tasks").isArray());

    const QString parent = m_store->createTask(QStringLiteral("父任务"));
    const QString child = m_store->createSubtask(QStringLiteral("子任务"), parent);
    const QString originalRevision = QString::number(m_store->entityRevisions().value(parent));
    const auto deleted = request("PATCH", taskPath(parent), {{"revision", originalRevision}, {"deleted", true}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    request("DELETE", taskPath(parent), {{"revision", deleted.value("revision")}});
    QCOMPARE(m_status, 200);
    QVERIFY(m_store->entity(parent).id.isEmpty());
    QVERIFY(m_store->entity(child).id.isEmpty());
}

void WebTaskApiTests::textStatisticsMatchDetailPopup()
{
    const QString body = QStringLiteral("**bold** <u>under</u> <mark data-color=\"yellow\">lit</mark> ")
        + QString::fromUtf8("\xF0\x9F\x98\x80");
    const auto stats = request("POST", QStringLiteral("/api/v1/statistics"),
        {{"title", "Two words"}, {"body", body}, {"checklist", QJsonArray{"check item"}}});
    QCOMPARE(m_status, 200);
    QCOMPARE(stats.value("words").toInt(), 7);
    QCOMPARE(stats.value("characters").toInt(), 35);
    QCOMPARE(statisticsPlainText(QStringLiteral("```html\n<mark data-color=\"yellow\">literal</mark> <u>code</u>\n```\n[存储文字](kl:abc) ![alt](image.png)")),
        QStringLiteral("\n<mark data-color=\"yellow\">literal</mark> <u>code</u>\n\n存储文字 !alt"));
    request("POST", QStringLiteral("/api/v1/statistics"),
        {{"title", "x"}, {"body", true}, {"checklist", QJsonArray{}}});
    QCOMPARE(m_status, 400);
    request("GET", QStringLiteral("/api/v1/statistics"));
    QCOMPARE(m_status, 405);
}

void WebTaskApiTests::clearScheduleRemovesOnlyPrimaryReminder()
{
    const QString id = m_store->createTask(QStringLiteral("清除日程"));
    const auto when = QDateTime(QDate(2028, 3, 8), QTime(10, 0), Qt::UTC);
    Entity scheduled = m_store->entity(id);
    scheduled.dueAt = when;
    scheduled.recurrence = QStringLiteral("daily");
    QVERIFY(m_store->saveTask(scheduled));
    const auto primary = m_store->addReminder(id, when.addDays(-1));
    const auto sibling = m_store->addReminder(id, when.addDays(1));
    QVERIFY(!primary.id.isEmpty() && !sibling.id.isEmpty());
    const auto current = firstTask();
    request("PATCH", taskPath(id), {{"revision", current.value("revision")}, {"clearPrimaryReminder", 1}});
    QCOMPARE(m_status, 400);
    QCOMPARE(firstTask(), current);
    const auto cleared = request("PATCH", taskPath(id), {{"revision", current.value("revision")},
        {"allDayDate", QJsonValue()}, {"startAtUtcMs", QJsonValue()}, {"dueAtUtcMs", QJsonValue()},
        {"recurrence", "none"}, {"clearPrimaryReminder", true}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(cleared.value("allDayDate").isNull());
    QVERIFY(cleared.value("startAtUtcMs").isNull());
    QVERIFY(cleared.value("dueAtUtcMs").isNull());
    QCOMPARE(cleared.value("recurrence").toString(), QStringLiteral("none"));
    const auto reminders = cleared.value("reminders").toArray();
    QCOMPARE(reminders.size(), 1);
    QCOMPARE(reminders.first().toObject().value("id").toString(), sibling.id);
    QCOMPARE(m_store->entity(id).reminders.size(), 1);
    QCOMPARE(m_store->entity(id).reminderAt, sibling.triggerAt);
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
    const auto renamed = request("PATCH", rowPath, {{"revision", checked.value("revision")},
        {"text", QStringLiteral("  已核对地址  ")}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(renamed.value("checklist").toArray().first().toObject().value("id").toString(), itemId);
    QCOMPARE(renamed.value("checklist").toArray().first().toObject().value("text").toString(), QStringLiteral("已核对地址"));
    QVERIFY(renamed.value("checklist").toArray().first().toObject().value("done").toBool());
    request("DELETE", rowPath);
    QCOMPARE(m_status, 400);
    request("DELETE", rowPath, {{"revision", revision}});
    QCOMPARE(m_status, 409);
    request("DELETE", rowPath, {{"revision", renamed.value("revision")}, {"done", false}});
    QCOMPARE(m_status, 400);
    QCOMPARE(firstTask(), renamed);
    const auto second = request("POST", path, {{"revision", renamed.value("revision")}, {"text", "keep"}})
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

void WebTaskApiTests::duplicateCommand()
{
    const QString missing = taskPath(newUuid()) + QStringLiteral("/duplicate");
    request("POST", missing, {{"revision", "1"}});
    QCOMPARE(m_status, 404);                                                  // 任务不存在
    request("POST", missing + QStringLiteral("/extra"), {{"revision", "1"}});
    QCOMPARE(m_status, 404);
    request("POST", tasks + QStringLiteral("/not-a-uuid/duplicate"), {{"revision", "1"}});
    QCOMPARE(m_status, 404);

    const QString list = m_store->createList(QStringLiteral("副本"));
    const QString source = m_store->createTask(QStringLiteral("原件"), list, QString(), QString(), QDate(2028, 2, 27),
        QDateTime(), QDateTime(), QDateTime(), QString(), QDate(2028, 3, 1));
    QVERIFY(isUuid(source));
    QVERIFY(isUuid(m_store->createSubtask(QStringLiteral("子任务"), source)));
    const QString checked = m_store->addChecklistItem(source, QStringLiteral("已完成项"));
    QVERIFY(isUuid(checked));
    QVERIFY(m_store->setChecklistDone(checked, true));
    QVERIFY(isUuid(m_store->addChecklistItem(source, QStringLiteral("待办项"))));
    const QDateTime when(QDate(2028, 2, 26), QTime(9, 0), Qt::UTC);
    QVERIFY(isUuid(m_store->addReminder(source, when).id));
    QVERIFY(isUuid(m_store->addReminder(source, when.addDays(1)).id));
    Entity tagged = m_store->entity(source);
    tagged.priority = 2;
    tagged.tags << QStringLiteral("工作") << QStringLiteral("紧急");
    QVERIFY(m_store->saveTask(tagged));
    const QString path = taskPath(source) + QStringLiteral("/duplicate");
    request("GET", path);                                                     // 只接受 POST
    QCOMPARE(m_status, 405);
    request("DELETE", path, {{"revision", "1"}});
    QCOMPARE(m_status, 405);
    request("PATCH", path, {{"revision", "1"}});
    QCOMPARE(m_status, 405);
    for (const QJsonObject &body : {QJsonObject{}, QJsonObject{{"revision", 1}}, QJsonObject{{"revision", "01"}},
             QJsonObject{{"revision", "0"}}, QJsonObject{{"title", "x"}},
             QJsonObject{{"revision", "1"}, {"title", "x"}}, QJsonObject{{"revision", "1"}, {"parentId", newUuid()}}}) {
        const auto result = request("POST", path, body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    request("POST", path, {{"revision", "999"}});
    QCOMPARE(m_status, 409);                                                  // 版本号已过期
    const int count = m_store->entities().size();
    QVERIFY(m_store->setListArchived(list, true));
    request("POST", path, {{"revision", QString::number(m_store->entityRevisions().value(source))}});
    QCOMPARE(m_status, 409);                                                  // 已归档清单
    QVERIFY(m_store->setListArchived(list, false));
    QVERIFY(m_store->trashTask(source));
    request("POST", path, {{"revision", QString::number(m_store->entityRevisions().value(source))}});
    QCOMPARE(m_status, 409);                                                  // 回收站
    QVERIFY(m_store->restoreTask(source));
    QCOMPARE(m_store->entities().size(), count);

    // 成功：返回 {task}，是新副本而不是原件；复制语义全部来自 Store 的 cloneTask。
    const QJsonObject original = snapshotTask(source);
    QSignalSpy changed(m_api.get(), &WebTaskApi::snapshotChanged);
    const auto copy = request("POST", path, {{"revision", original.value("revision")}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QVERIFY(!changed.isEmpty());
    const QString copyId = copy.value("id").toString();
    QVERIFY(isUuid(copyId));
    QVERIFY(copyId != source);
    QCOMPARE(copy.value("revision").toString(), QStringLiteral("1"));
    QCOMPARE(copy.value("title").toString(), QStringLiteral("原件"));
    QCOMPARE(copy.value("listId").toString(), list);
    QVERIFY(copy.value("parentId").isNull());
    QCOMPARE(copy.value("status").toString(), QStringLiteral("active"));
    QVERIFY(!copy.value("completed").toBool() && !copy.value("deleted").toBool());
    QCOMPARE(copy.value("priority").toInt(), 2);
    QCOMPARE(copy.value("tags").toArray(), original.value("tags").toArray());
    QCOMPARE(copy.value("allDayDate").toString(), QStringLiteral("2028-02-27"));
    QCOMPARE(copy.value("allDayEndDate").toString(), QStringLiteral("2028-03-01"));
    // 检查项换新 id，文字与完成状态照抄；提醒按核心语义不复制。
    const QJsonArray originalItems = original.value("checklist").toArray(), items = copy.value("checklist").toArray();
    QCOMPARE(originalItems.size(), 2);
    QCOMPARE(items.size(), 2);
    QSet<QString> itemIds;
    for (int i = 0; i < items.size(); ++i) {
        const QJsonObject item = items.at(i).toObject();
        QVERIFY(isUuid(item.value("id").toString()));
        QVERIFY(item.value("id").toString() != originalItems.at(i).toObject().value("id").toString());
        QCOMPARE(item.value("text").toString(), originalItems.at(i).toObject().value("text").toString());
        QCOMPARE(item.value("done").toBool(), originalItems.at(i).toObject().value("done").toBool());
        itemIds.insert(item.value("id").toString());
    }
    QCOMPARE(itemIds.size(), 2);
    QVERIFY(items.at(0).toObject().value("done").toBool() && !items.at(1).toObject().value("done").toBool());
    QCOMPARE(copy.value("reminders").toArray().size(), 0);
    const Entity copyEntity = m_store->entity(copyId);
    QCOMPARE(copyEntity.reminders.size(), 0);
    QCOMPARE(copyEntity.checklist.size(), 2);
    for (const ChecklistItem &item : copyEntity.checklist) QCOMPARE(item.entityId, copyId);
    // 原件及其子任务、提醒、检查项 id 完全不变；副本不带走子任务。
    QCOMPARE(snapshotTask(source), original);
    QCOMPARE(m_store->entity(source).reminders.size(), 2);
    QCOMPARE(m_store->entity(source).checklist.first().id, checked);
    int sourceChildren = 0, copyChildren = 0;
    for (const Entity &entity : m_store->entities()) {
        if (entity.parentId == source) ++sourceChildren;
        if (entity.parentId == copyId) ++copyChildren;
    }
    QCOMPARE(sourceChildren, 1);
    QCOMPARE(copyChildren, 0);
    QCOMPARE(m_store->entities().size(), count + 1);
    QCOMPARE(snapshotTask(copyId), copy);
    reopen();
    QCOMPARE(snapshotTask(copyId), copy);
    QCOMPARE(snapshotTask(source), original);
    // 笔记同样可以复制，副本仍是笔记。
    const QString note = m_store->createNote(QStringLiteral("笔记"));
    const auto noteCopy = request("POST", taskPath(note) + QStringLiteral("/duplicate"), {{"revision", "1"}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(noteCopy.value("kind").toString(), QStringLiteral("note"));
    QVERIFY(noteCopy.value("id").toString() != note);
}

void WebTaskApiTests::convertCommand()
{
    const QString missing = taskPath(newUuid()) + QStringLiteral("/convert");
    request("POST", missing, {{"revision", "1"}, {"kind", "note"}});
    QCOMPARE(m_status, 404);
    request("POST", missing + QStringLiteral("/extra"), {{"revision", "1"}, {"kind", "note"}});
    QCOMPARE(m_status, 404);

    const QDate start(2028, 2, 27), end(2028, 3, 1);
    const QDateTime when(QDate(2028, 2, 26), QTime(9, 0), Qt::UTC);
    const QString id = m_store->createTask(QStringLiteral("转换"), QString(), QString(), QString(), start, QDateTime(),
                                           QDateTime(), when, QStringLiteral("daily"), end);
    QVERIFY(isUuid(id));
    QVERIFY(isUuid(m_store->addChecklistItem(id, QStringLiteral("保留清单项"))));
    Entity tagged = m_store->entity(id);
    tagged.priority = 3;
    tagged.tags << QStringLiteral("转换");
    QVERIFY(m_store->saveTask(tagged));
    const QString parentId = m_store->createTask(QStringLiteral("父任务"));
    const QString childId = m_store->createSubtask(QStringLiteral("有父"), parentId);
    QVERIFY(isUuid(childId));
    const QString list = m_store->createList(QStringLiteral("归档转换"));
    const QString archivedId = m_store->createTask(QStringLiteral("归档清单里的任务"), list);
    const QString path = taskPath(id) + QStringLiteral("/convert");
    const auto revisions = m_store->entityRevisions();
    request("GET", path);                                                     // 只接受 POST
    QCOMPARE(m_status, 405);
    request("DELETE", path, {{"revision", "1"}});
    QCOMPARE(m_status, 405);
    request("PATCH", path, {{"revision", "1"}, {"kind", "note"}});
    QCOMPARE(m_status, 405);
    // 版本号先于其他字段校验（与 PATCH 一致）：格式错误是 400，格式正确但过期是 409。
    const QString current = QString::number(revisions.value(id));
    for (const QJsonObject &body : {QJsonObject{}, QJsonObject{{"revision", current}}, QJsonObject{{"kind", "note"}},
             QJsonObject{{"revision", 1}, {"kind", "note"}}, QJsonObject{{"revision", "01"}, {"kind", "note"}},
             QJsonObject{{"revision", current}, {"kind", 1}}, QJsonObject{{"revision", current}, {"kind", true}},
             QJsonObject{{"revision", current}, {"kind", "Task"}}, QJsonObject{{"revision", current}, {"kind", "notes"}},
             QJsonObject{{"revision", current}, {"kind", "note"}, {"title", "x"}},
             QJsonObject{{"revision", current}, {"kinds", "note"}}}) {
        const auto result = request("POST", path, body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    request("POST", path, {{"revision", "999"}, {"kind", "note"}});
    QCOMPARE(m_status, 409);                                                  // 版本号已过期
    QCOMPARE(m_store->entityRevisions(), revisions);
    request("POST", path, {{"revision", current}, {"kind", "task"}});
    QCOMPARE(m_status, 400);                                                  // 与当前类型相同

    // 父子限制沿用 Store 的拒绝规则，拒绝后状态不变。
    auto result = request("POST", taskPath(childId) + QStringLiteral("/convert"), {{"revision", "1"}, {"kind", "note"}});
    QCOMPARE(m_status, 409);
    QVERIFY(result.value("error").toString().contains(QStringLiteral("不能转为笔记")));
    result = request("POST", taskPath(parentId) + QStringLiteral("/convert"),
        {{"revision", QString::number(revisions.value(parentId))}, {"kind", "note"}});
    QCOMPARE(m_status, 409);
    QVERIFY(result.value("error").toString().contains(QStringLiteral("不能转为笔记")));
    QCOMPARE(m_store->entityRevisions(), revisions);
    QVERIFY(m_store->setListArchived(list, true));
    request("POST", taskPath(archivedId) + QStringLiteral("/convert"), {{"revision", "1"}, {"kind", "note"}});
    QCOMPARE(m_status, 409);                                                  // 已归档清单
    QVERIFY(m_store->setListArchived(list, false));
    QVERIFY(m_store->trashTask(id));
    request("POST", path, {{"revision", QString::number(m_store->entityRevisions().value(id))}, {"kind", "note"}});
    QCOMPARE(m_status, 409);                                                  // 回收站
    QVERIFY(m_store->restoreTask(id));
    QCOMPARE(m_store->entity(childId).kind, EntityKind::Task);
    QCOMPARE(m_store->entity(parentId).kind, EntityKind::Task);
    QCOMPARE(m_store->entity(archivedId).kind, EntityKind::Task);
    QCOMPARE(m_store->entity(id).kind, EntityKind::Task);

    // 任务 -> 笔记：单事务原地改类型，其余字段保留。
    const QJsonObject before = snapshotTask(id);
    QCOMPARE(before.value("reminders").toArray().size(), 1);
    const QString reminderId = before.value("reminders").toArray().first().toObject().value("id").toString();
    QVERIFY(isUuid(reminderId));
    QSignalSpy changed(m_api.get(), &WebTaskApi::snapshotChanged);
    const auto note = request("POST", path, {{"revision", before.value("revision")}, {"kind", "note"}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(!changed.isEmpty());
    QCOMPARE(note.value("id").toString(), id);
    QCOMPARE(note.value("kind").toString(), QStringLiteral("note"));
    QVERIFY(note.value("revision") != before.value("revision"));
    // 笔记保留日期供月历/过滤读取，但提醒与重复继续暂停展示。
    QCOMPARE(note.value("allDayDate"), before.value("allDayDate"));
    QCOMPARE(note.value("allDayEndDate"), before.value("allDayEndDate"));
    QCOMPARE(note.value("effectiveDate"), before.value("effectiveDate"));
    QCOMPARE(note.value("startAtUtcMs"), before.value("startAtUtcMs"));
    QCOMPARE(note.value("dueAtUtcMs"), before.value("dueAtUtcMs"));
    QCOMPARE(note.value("recurrence").toString(), QStringLiteral("none"));
    QCOMPARE(note.value("recurrenceCycle").toInt(), 0);
    QVERIFY(!note.value("continuousReminder").toBool(true));
    QCOMPARE(note.value("reminders").toArray().size(), 0);
    // 其余内容照旧。
    QCOMPARE(note.value("title").toString(), before.value("title").toString());
    QCOMPARE(note.value("checklist").toArray(), before.value("checklist").toArray());
    QCOMPARE(note.value("tags").toArray(), before.value("tags").toArray());
    QCOMPARE(note.value("priority").toInt(), 3);
    QCOMPARE(note.value("listId"), before.value("listId"));
    QCOMPARE(snapshotTask(id), note);
    // 底层恢复：Store 与数据库原样保留，页面隐藏不等于清列。
    const Entity stored = m_store->entity(id);
    QCOMPARE(stored.kind, EntityKind::Note);
    QCOMPARE(stored.allDayDate, start);
    QCOMPARE(stored.allDayEndDate, end);
    QCOMPARE(stored.recurrence, QStringLiteral("daily"));
    QCOMPARE(stored.reminders.size(), 1);
    QSqlQuery row(Database::instance().connection());
    QVERIFY(row.exec(QStringLiteral("SELECT kind,all_day_date,all_day_end_date FROM entities WHERE id='%1'").arg(id)));
    QVERIFY(row.next());
    QCOMPARE(row.value(0).toString(), QStringLiteral("note"));
    QCOMPARE(row.value(1).toString(), QStringLiteral("2028-02-27"));
    QCOMPARE(row.value(2).toString(), QStringLiteral("2028-03-01"));
    QSqlQuery reminderRows(Database::instance().connection());
    QVERIFY(reminderRows.exec(QStringLiteral("SELECT COUNT(*) FROM reminders WHERE entity_id='%1'").arg(id)));
    QVERIFY(reminderRows.next());
    QCOMPARE(reminderRows.value(0).toInt(), 1);
    // 笔记不会继续触发提醒，也不能借提醒路由或“清除主提醒”改动被暂停的提醒。
    ReminderScheduler scheduler(m_store.get());
    QSignalSpy triggered(&scheduler, &ReminderScheduler::reminderTriggered);
    scheduler.checkDue(when.addSecs(3600));
    QCOMPARE(triggered.size(), 0);
    request("POST", taskPath(id) + QStringLiteral("/reminders"), {{"triggerAtUtcMs", double(when.toMSecsSinceEpoch())}});
    QCOMPARE(m_status, 409);
    request("DELETE", taskPath(id) + QStringLiteral("/reminders/") + reminderId, {});
    QCOMPARE(m_status, 409);
    request("PATCH", taskPath(id), {{"revision", note.value("revision")}, {"clearPrimaryReminder", true}});
    QCOMPARE(m_status, 400);
    request("PATCH", taskPath(id), {{"revision", note.value("revision")}, {"allDayDate", QJsonValue()}});
    QCOMPARE(m_status, 400);
    request("PATCH", taskPath(id), {{"revision", note.value("revision")}, {"completed", true}});
    QCOMPARE(m_status, 400);
    QCOMPARE(m_store->entity(id).reminders.size(), 1);
    QCOMPARE(m_store->entity(id).allDayEndDate, end);
    reopen();
    QCOMPARE(snapshotTask(id), note);                                         // 重开后仍是笔记，日期仍在、提醒/重复仍暂停
    QCOMPARE(m_store->entity(id).allDayEndDate, end);

    // 笔记 -> 任务：日程、提醒、重复恢复原值。
    const auto restored = request("POST", path, {{"revision", note.value("revision")}, {"kind", "task"}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(restored.value("kind").toString(), QStringLiteral("task"));
    QCOMPARE(restored.value("allDayDate").toString(), QStringLiteral("2028-02-27"));
    QCOMPARE(restored.value("allDayEndDate").toString(), QStringLiteral("2028-03-01"));
    QCOMPARE(restored.value("effectiveDate").toString(), QStringLiteral("2028-02-27"));
    QCOMPARE(restored.value("recurrence").toString(), QStringLiteral("daily"));
    QCOMPARE(restored.value("reminders").toArray().size(), 1);
    QCOMPARE(restored.value("reminders").toArray().first().toObject().value("id").toString(), reminderId);
    QCOMPARE(restored.value("checklist").toArray(), before.value("checklist").toArray());
    QCOMPARE(restored.value("priority").toInt(), 3);
    QVERIFY(restored.value("revision") != note.value("revision"));
    ReminderScheduler restoredScheduler(m_store.get());
    QSignalSpy restoredTriggered(&restoredScheduler, &ReminderScheduler::reminderTriggered);
    restoredScheduler.checkDue(when.addSecs(3600));
    QCOMPARE(restoredTriggered.size(), 1);
    QCOMPARE(restoredTriggered.first().at(0).toString(), id);
    QVERIFY(m_store->load());
    QCOMPARE(m_store->entity(id).kind, EntityKind::Task);
    request("POST", path, {{"revision", note.value("revision")}, {"kind", "note"}});
    QCOMPARE(m_status, 409);                                                  // 上一次转换已推进版本号
    // 没有日程的笔记转成任务后也没有日程。
    const QString plainNote = m_store->createNote(QStringLiteral("普通笔记"));
    const auto asTask = request("POST", taskPath(plainNote) + QStringLiteral("/convert"), {{"revision", "1"}, {"kind", "task"}})
        .value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(asTask.value("kind").toString(), QStringLiteral("task"));
    QVERIFY(asTask.value("allDayDate").isNull() && asTask.value("reminders").toArray().isEmpty());
}

void WebTaskApiTests::patchRewritesCompleteRemindersWithSchedule()
{
    const QDateTime t1 = QDateTime(QDate(2026, 10, 10), QTime(1, 0), Qt::UTC);
    const QDateTime t2 = QDateTime(QDate(2026, 10, 11), QTime(1, 0), Qt::UTC);
    const QDateTime t3 = QDateTime(QDate(2026, 10, 9), QTime(1, 0), Qt::UTC);
    const auto created = request("POST", tasks, {{"title", "完整提醒草稿"}, {"allDayDate", "2026-10-09"},
        {"recurrence", "daily"}, {"continuousReminder", true},
        {"reminders", QJsonArray{double(t1.toMSecsSinceEpoch()), double(t2.toMSecsSinceEpoch())}}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString id = created.value("id").toString();
    QVERIFY(created.value("continuousReminder").toBool());
    QCOMPARE(created.value("recurrenceCycle").toInt(), 0);
    QCOMPARE(created.value("recurrence").toString(), QStringLiteral("daily"));
    const QJsonArray initialReminders = created.value("reminders").toArray();
    QCOMPARE(initialReminders.size(), 2);
    const QString firstId = initialReminders.at(0).toObject().value("id").toString();
    const QString secondId = initialReminders.at(1).toObject().value("id").toString();
    QVERIFY(isUuid(firstId) && isUuid(secondId) && firstId != secondId);
    QVERIFY(m_store->markReminderDelivered(firstId, t1, t1));
    QVERIFY(m_store->markReminderDelivered(secondId, t2, t2.addSecs(5)));
    auto deliveryCount = [&](const QString &reminderId) {
        QSqlQuery query(Database::instance().connection());
        query.prepare(QStringLiteral("SELECT COUNT(*) FROM reminder_deliveries WHERE reminder_id=?"));
        query.addBindValue(reminderId);
        return query.exec() && query.next() ? query.value(0).toInt() : -1;
    };
    QCOMPARE(deliveryCount(firstId), 1);
    QCOMPARE(deliveryCount(secondId), 1);

    const qint64 revision = m_store->entityRevisions().value(id);
    const auto edited = request("PATCH", taskPath(id), {{"revision", QString::number(revision)},
        {"allDayDate", "2026-10-09"},
        {"recurrence", "RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY"},
        {"continuousReminder", false},
        {"reminders", QJsonArray{
            QJsonObject{{"triggerAtUtcMs", double(t3.toMSecsSinceEpoch())}},
            QJsonObject{{"id", firstId}, {"triggerAtUtcMs", double(t1.toMSecsSinceEpoch())}}
        }}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(m_store->entityRevisions().value(id), revision + 1);
    QCOMPARE(edited.value("revision").toString(), QString::number(revision + 1));
    QCOMPARE(edited.value("recurrence").toString(), QStringLiteral("FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY"));
    QVERIFY(!edited.value("continuousReminder").toBool(true));
    const QJsonArray rewritten = edited.value("reminders").toArray();
    QCOMPARE(rewritten.size(), 2);
    const QJsonObject fresh = rewritten.at(0).toObject(), kept = rewritten.at(1).toObject();
    const QString freshId = fresh.value("id").toString();
    QVERIFY(isUuid(freshId) && freshId != firstId && freshId != secondId);
    QCOMPARE(fresh.value("triggerAtUtcMs").toDouble(), double(t3.toMSecsSinceEpoch()));
    QVERIFY(!fresh.value("delivered").toBool(true));
    QCOMPARE(kept.value("id").toString(), firstId);
    QCOMPARE(kept.value("triggerAtUtcMs").toDouble(), double(t1.toMSecsSinceEpoch()));
    QVERIFY(kept.value("delivered").toBool()); // 相同 id 与 trigger 保留旧投递
    QCOMPARE(m_store->entity(id).reminderAt, t3);
    QCOMPARE(deliveryCount(firstId), 1);
    QCOMPARE(deliveryCount(secondId), 0);
    QCOMPARE(deliveryCount(freshId), 0);
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM reminders WHERE entity_id='%1'").arg(id)).toInt(), 2);
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM entities WHERE id='%1'").arg(id)).toInt(), 1);

    // 修改已有提醒的 trigger：同一 id 的旧投递失效并删除。
    const QDateTime newer = t1.addSecs(3600);
    const auto changed = request("PATCH", taskPath(id), {{"revision", QString::number(revision + 1)},
        {"reminders", QJsonArray{
            QJsonObject{{"id", freshId}, {"triggerAtUtcMs", double(t3.toMSecsSinceEpoch())}},
            QJsonObject{{"id", firstId}, {"triggerAtUtcMs", double(newer.toMSecsSinceEpoch())}}
        }}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(m_store->entityRevisions().value(id), revision + 2);
    const QJsonObject changedKept = changed.value("reminders").toArray().at(1).toObject();
    QCOMPARE(changedKept.value("id").toString(), firstId);
    QVERIFY(!changedKept.value("delivered").toBool(true));
    QCOMPARE(deliveryCount(firstId), 0);
    QCOMPARE(deliveryCount(freshId), 0);
    QCOMPARE(m_store->entity(id).reminders.at(1).triggerAt, newer);

    // 完整草稿可清空：删掉两条提醒，描述字段归零。
    const auto cleared = request("PATCH", taskPath(id), {{"revision", QString::number(revision + 2)},
        {"reminders", QJsonArray{}}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(cleared.value("reminders").toArray().isEmpty());
    QVERIFY(!m_store->entity(id).reminderAt.isValid());
    QCOMPARE(m_store->entityRevisions().value(id), revision + 3);
    reopen();
    QCOMPARE(snapshotTask(id), cleared);

    // 清单快照输出 pinned。
    const auto list = request("POST", lists, {{"name", "置顶清单"}}).value("list").toObject();
    QCOMPARE(m_status, 201);
    QVERIFY(!list.value("pinned").toBool(true));
    TaskList row;
    for (const TaskList &candidate : m_store->lists()) if (candidate.id == list.value("id").toString()) row = candidate;
    QVERIFY(!row.id.isEmpty());
    row.pinned = true;
    QVERIFY2(m_store->saveList(row), qPrintable(m_store->lastError()));
    bool foundPinned = false;
    for (const QJsonValue &value : request("GET", tasks).value("lists").toArray()) {
        const QJsonObject candidate = value.toObject();
        if (candidate.value("id").toString() != row.id) continue;
        QVERIFY(candidate.value("pinned").toBool());
        foundPinned = true;
    }
    QVERIFY(foundPinned);
}

void WebTaskApiTests::patchReminderDraftValidationAndConflicts()
{
    const QString other = m_store->createTask(QStringLiteral("其他任务"));
    const QDateTime foreignTrigger = QDateTime(QDate(2026, 11, 1), QTime(1, 0), Qt::UTC);
    const TaskReminder foreign = m_store->addReminder(other, foreignTrigger);
    QVERIFY(!foreign.id.isEmpty());
    const QString id = m_store->createTask(QStringLiteral("草稿校验"));
    Entity initial = m_store->entity(id);
    initial.allDayDate = QDate(2026, 11, 1);
    QVERIFY(m_store->saveTask(initial));
    const QDateTime t1 = QDateTime(QDate(2026, 11, 1), QTime(2, 0), Qt::UTC);
    const QDateTime t2 = QDateTime(QDate(2026, 11, 2), QTime(2, 0), Qt::UTC);
    const TaskReminder keep = m_store->addReminder(id, t1);
    QVERIFY(isUuid(keep.id));
    QVERIFY(m_store->markReminderDelivered(keep.id, t1, t1));
    const qint64 revision = m_store->entityRevisions().value(id);
    const QString revisionText = QString::number(revision);
    auto reminderCount = [&]() {
        QSqlQuery query(Database::instance().connection());
        query.prepare(QStringLiteral("SELECT COUNT(*) FROM reminders WHERE entity_id=?"));
        query.addBindValue(id);
        if (query.exec() && query.next()) return query.value(0).toInt();
        return -1;
    };
    auto deliveryCount = [&]() {
        QSqlQuery query(Database::instance().connection());
        query.prepare(QStringLiteral("SELECT COUNT(*) FROM reminder_deliveries WHERE reminder_id=?"));
        query.addBindValue(keep.id);
        if (query.exec() && query.next()) return query.value(0).toInt();
        return -1;
    };
    const auto dbState = [&]() -> QVariantList {
        QSqlQuery query(Database::instance().connection());
        QVariantList values;
        if (query.exec(QStringLiteral("SELECT continuous_reminder,recurrence_series_id,all_day_date,revision FROM entities WHERE id='%1'").arg(id)) && query.next())
            for (int i = 0; i < 4; ++i) values << query.value(i);
        return values;
    };
    const auto expectRejected = [&](const QJsonObject &body, int expectedStatus) {
        const auto revisions = m_store->entityRevisions();
        const int entities = m_store->entities().size();
        const int reminders = reminderCount();
        const int deliveries = deliveryCount();
        const QVariantList state = dbState();
        const auto result = request("PATCH", taskPath(id), body);
        QCOMPARE(m_status, expectedStatus);
        QVERIFY(!result.value("error").toString().isEmpty());
        QCOMPARE(m_store->entityRevisions(), revisions);
        QCOMPARE(m_store->entities().size(), entities);
        QCOMPARE(reminderCount(), reminders);
        QCOMPARE(deliveryCount(), deliveries);
        QCOMPARE(dbState(), state);
    };
    const double t2Ms = double(t2.toMSecsSinceEpoch());
    const QJsonArray validDraft{QJsonObject{{"id", keep.id}, {"triggerAtUtcMs", double(t1.toMSecsSinceEpoch())}}};
    const QList<QJsonObject> badBodies = {
        {{"revision", revisionText}, {"reminders", 5}},
        {{"revision", revisionText}, {"reminders", QStringLiteral("[]")}},
        {{"revision", revisionText}, {"reminders", QJsonObject{}}},
        {{"revision", revisionText}, {"reminders", QJsonValue()}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonValue()}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QStringLiteral("x")}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonArray{t2Ms}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"id", keep.id}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", t2Ms}, {"extra", 1}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"id", 1}, {"triggerAtUtcMs", t2Ms}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"id", QStringLiteral("bad")}, {"triggerAtUtcMs", t2Ms}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"id", newUuid()}, {"triggerAtUtcMs", t2Ms}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"id", foreign.id}, {"triggerAtUtcMs", t2Ms}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"id", keep.id}, {"triggerAtUtcMs", t2Ms}},
                                                            QJsonObject{{"id", keep.id}, {"triggerAtUtcMs", double(t1.toMSecsSinceEpoch())}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", 1.5}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", true}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", QStringLiteral("1700000000000")}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", QJsonValue()}}}}},
        {{"revision", revisionText}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", 1e18}}}}},
        {{"revision", revisionText}, {"reminders", validDraft}, {"clearPrimaryReminder", true}},
        {{"revision", revisionText}, {"reminders", validDraft}, {"clearPrimaryReminder", false}},
        {{"revision", revisionText}, {"reminders", validDraft}, {"continuousReminder", 1}},
        {{"revision", revisionText}, {"reminders", validDraft}, {"continuousReminder", QStringLiteral("true")}},
        // 同一 PATCH 内日期/规则/持续开关与非法提醒整单拒绝。
        {{"revision", revisionText}, {"allDayDate", "2026-12-01"}, {"recurrence", "weekly"},
         {"continuousReminder", true}, {"reminders", QJsonArray{QJsonObject{{"id", foreign.id}, {"triggerAtUtcMs", t2Ms}}}}},
        // 节假日数据未知的日期/规则也不能顺带写入完整提醒。
        {{"revision", revisionText}, {"allDayDate", "2028-01-01"},
         {"recurrence", "RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY"}, {"reminders", validDraft}}
    };
    for (const QJsonObject &body : badBodies) expectRejected(body, 400);
    // 过期版本即使整单合法也零写入。
    expectRejected({{"revision", QString::number(revision - 1)}, {"allDayDate", "2026-12-01"},
        {"recurrence", "weekly"}, {"continuousReminder", true},
        {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", t2Ms}}}}}, 409);

    const QString note = m_store->createNote(QStringLiteral("笔记草稿校验"));
    const QString noteRevision = QString::number(m_store->entityRevisions().value(note));
    for (const QJsonObject &body : QList<QJsonObject>{
             {{"revision", noteRevision}, {"reminders", QJsonArray{}}},
             {{"revision", noteRevision}, {"continuousReminder", true}},
             {{"revision", noteRevision}, {"recurrence", "daily"}},
             {{"revision", noteRevision}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", t2Ms}}}}},
             {{"revision", noteRevision}, {"continuousReminder", false}}}) {
        const auto result = request("PATCH", taskPath(note), body);
        QCOMPARE(m_status, 400);
        QVERIFY(!result.value("error").toString().isEmpty());
    }
    const auto noteSnapshot = snapshotTask(note);
    request("POST", tasks, {{"title", "笔记创建"}, {"kind", "note"}, {"continuousReminder", true}});
    QCOMPARE(m_status, 400);
    request("POST", tasks, {{"title", "笔记创建"}, {"kind", "note"}, {"reminders", QJsonArray{}}});
    QCOMPARE(m_status, 400);
    request("POST", tasks, {{"title", "笔记创建"}, {"kind", "note"}, {"reminders", QJsonArray{t2Ms}}});
    QCOMPARE(m_status, 400);
    request("POST", tasks, {{"title", "类型错误"}, {"continuousReminder", 1}});
    QCOMPARE(m_status, 400);
    request("POST", tasks, {{"title", "对象数组错误"}, {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", t2Ms}}}}});
    QCOMPARE(m_status, 400);
    QCOMPARE(snapshotTask(note), noteSnapshot);
    QCOMPARE(m_store->entityRevisions().value(note), noteRevision.toLongLong());

    // 合法草稿：保留旧提醒投递，新增一条同任务提醒，并同时切换持续开关。
    const auto accepted = request("PATCH", taskPath(id), {{"revision", revisionText},
        {"continuousReminder", true},
        {"reminders", QJsonArray{
            QJsonObject{{"id", keep.id}, {"triggerAtUtcMs", double(t1.toMSecsSinceEpoch())}},
            QJsonObject{{"triggerAtUtcMs", t2Ms}}
        }}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QCOMPARE(m_store->entityRevisions().value(id), revision + 1);
    QVERIFY(accepted.value("continuousReminder").toBool());
    const QJsonArray finalReminders = accepted.value("reminders").toArray();
    QCOMPARE(finalReminders.size(), 2);
    QCOMPARE(finalReminders.at(0).toObject().value("id").toString(), keep.id);
    QVERIFY(finalReminders.at(0).toObject().value("delivered").toBool());
    QVERIFY(!finalReminders.at(1).toObject().value("delivered").toBool(true));
    QCOMPARE(deliveryCount(), 1);
    QCOMPARE(reminderCount(), 2);
}

void WebTaskApiTests::recurrenceApiContractsAndUnknownYears()
{
    const QDateTime trigger = QDateTime(QDate(2026, 10, 1), QTime(1, 0), Qt::UTC);
    const auto erule = request("POST", tasks, {{"title", "记忆曲线接口"}, {"allDayDate", "2026-10-01"},
        {"recurrence", "ERULE:NAME=FORGETTINGCURVE;CYCLE=0"}, {"continuousReminder", true},
        {"reminders", QJsonArray{double(trigger.toMSecsSinceEpoch())}}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString eruleId = erule.value("id").toString();
    QCOMPARE(erule.value("recurrence").toString(), QStringLiteral("NAME=FORGETTINGCURVE;CYCLE=0"));
    QCOMPARE(erule.value("recurrenceCycle").toInt(), 0);
    QVERIFY(erule.value("continuousReminder").toBool());
    QCOMPARE(erule.value("reminders").toArray().size(), 1);
    const auto taskWithoutCycle = request("POST", tasks, {{"title", "每日接口"}, {"allDayDate", "2026-10-01"},
        {"recurrence", "daily"}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(taskWithoutCycle.value("recurrenceCycle").toInt(), 0);
    QVERIFY(!taskWithoutCycle.value("continuousReminder").toBool(true));

    const int entitiesBefore = m_store->entities().size();
    const int seriesBefore = scalar(QStringLiteral("SELECT COUNT(*) FROM recurrence_series")).toInt();
    const auto rejectedCreate = request("POST", tasks, {{"title", "未知年份创建"},
        {"allDayDate", "2028-01-01"},
        {"recurrence", "RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY"}});
    QCOMPARE(m_status, 400);
    QVERIFY(rejectedCreate.value("error").toString().contains(QStringLiteral("节假日")));
    QCOMPARE(m_store->entities().size(), entitiesBefore);
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM recurrence_series")).toInt(), seriesBefore);

    const auto ordinary = request("POST", tasks, {{"title", "普通年份"}, {"allDayDate", "2028-01-01"},
        {"recurrence", "daily"}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    QCOMPARE(ordinary.value("recurrence").toString(), QStringLiteral("daily"));

    const auto cross = request("POST", tasks, {{"title", "跨年节假日"}, {"allDayDate", "2027-12-31"},
        {"recurrence", "RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY"}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString crossId = cross.value("id").toString();
    const qint64 crossRevision = m_store->entityRevisions().value(crossId);
    const int entitiesBeforeCompletion = m_store->entities().size();
    const auto completion = request("PATCH", taskPath(crossId),
        {{"revision", cross.value("revision")}, {"completed", true}});
    QCOMPARE(m_status, 400);
    QVERIFY(completion.value("error").toString().contains(QStringLiteral("节假日")));
    QVERIFY(!m_store->entity(crossId).completed);
    QCOMPARE(m_store->entityRevisions().value(crossId), crossRevision);
    QCOMPARE(m_store->entities().size(), entitiesBeforeCompletion);

    // 编辑已有节假日规则到未知年份：整单拒绝，零写入。
    const qint64 eruleRevision = m_store->entityRevisions().value(eruleId);
    const auto patch = request("PATCH", taskPath(eruleId), {{"revision", QString::number(eruleRevision)},
        {"allDayDate", "2028-01-01"},
        {"recurrence", "RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY"},
        {"reminders", QJsonArray{QJsonObject{{"triggerAtUtcMs", double(trigger.toMSecsSinceEpoch())}}}}});
    QCOMPARE(m_status, 400);
    QVERIFY(patch.value("error").toString().contains(QStringLiteral("节假日")));
    QCOMPARE(m_store->entityRevisions().value(eruleId), eruleRevision);
    QCOMPARE(m_store->entity(eruleId).allDayDate, QDate(2026, 10, 1));
    QCOMPARE(m_store->entity(eruleId).reminders.size(), 1);

    // 普通规则可跨越到 2028，不受节假日数据缺失影响。
    const auto ordinaryCross = request("POST", tasks, {{"title", "普通跨年"}, {"allDayDate", "2027-12-31"},
        {"recurrence", "daily"}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto done = request("PATCH", taskPath(ordinaryCross.value("id").toString()),
        {{"revision", ordinaryCross.value("revision")}, {"completed", true}}).value("task").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(done.value("completed").toBool());
    QCOMPARE(m_store->entities().size(), entitiesBeforeCompletion + 2);
}

void WebTaskApiTests::listPinnedAndDuplicateCommands()
{
    const auto initial = request("GET", tasks);
    QCOMPARE(m_status, 200);
    QVERIFY(initial.value("filters").isArray());
    const QString inbox = initial.value("inboxId").toString();
    const auto folder = request("POST", QStringLiteral("/api/v1/folders"),
        {{"name", "工作"}, {"icon", "📁"}}).value("folder").toObject();
    QCOMPARE(m_status, 201);
    const QString folderId = folder.value("id").toString();
    const auto listA = request("POST", lists, {{"name", "清单A"}, {"folderId", folderId},
        {"icon", "🗂"}, {"color", "#112233"}}).value("list").toObject();
    QCOMPARE(m_status, 201);
    const auto listB = request("POST", lists, {{"name", "清单B"}, {"folderId", folderId}}).value("list").toObject();
    QCOMPARE(m_status, 201);
    const QString aId = listA.value("id").toString(), bId = listB.value("id").toString();
    QVERIFY(isUuid(aId) && isUuid(bId));
    const int sortA = listA.value("sortOrder").toInt();
    const QString revisionA = listA.value("revision").toString();

    const auto pinned = request("PATCH", lists + QLatin1Char('/') + aId,
        {{"revision", revisionA}, {"pinned", true}}).value("list").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(pinned.value("pinned").toBool());
    QCOMPARE(pinned.value("sortOrder").toInt(), sortA);
    QCOMPARE(pinned.value("revision").toString(), QString::number(revisionA.toLongLong() + 1));
    QCOMPARE(scalar(QStringLiteral("SELECT pinned FROM lists WHERE id='%1'").arg(aId)).toInt(), 1);

    const auto indexOf = [](const QJsonArray &array, const QString &id) {
        for (int i = 0; i < array.size(); ++i)
            if (array.at(i).toObject().value("id").toString() == id) return i;
        return -1;
    };
    const QJsonArray listsNow = request("GET", tasks).value("lists").toArray();
    QVERIFY(indexOf(listsNow, aId) >= 0 && indexOf(listsNow, aId) < indexOf(listsNow, bId));

    const auto snapshotJson = [&]() {
        return QJsonDocument(request("GET", tasks).value("lists").toArray()).toJson(QJsonDocument::Compact);
    };
    const QByteArray beforeInvalid = snapshotJson();
    const QString pinnedRevision = pinned.value("revision").toString();
    const QString staleRevision = QString::number(pinnedRevision.toLongLong() - 1);
    for (const QJsonObject &body : {QJsonObject{{"revision", pinnedRevision}, {"pinned", 1}},
             QJsonObject{{"revision", pinnedRevision}, {"pinned", "true"}},
             QJsonObject{{"revision", pinnedRevision}, {"pinned", true}, {"name", "x"}},
             QJsonObject{{"revision", pinnedRevision}}}) {
        request("PATCH", lists + QLatin1Char('/') + aId, body);
        QCOMPARE(m_status, 400);
    }
    request("PATCH", lists + QLatin1Char('/') + aId, {{"revision", staleRevision}, {"pinned", false}});
    QCOMPARE(m_status, 409);
    request("PATCH", lists + QLatin1Char('/') + inbox, {{"revision", "1"}, {"pinned", true}});
    QCOMPARE(m_status, 400);
    request("PATCH", lists + QLatin1Char('/') + newUuid(), {{"revision", "1"}, {"pinned", true}});
    QCOMPARE(m_status, 404);
    request("POST", lists + QLatin1Char('/') + aId, {{"revision", pinnedRevision}, {"pinned", false}});
    QCOMPARE(m_status, 405);
    QCOMPARE(snapshotJson(), beforeInvalid);

    const auto unpinned = request("PATCH", lists + QLatin1Char('/') + aId,
        {{"revision", pinnedRevision}, {"pinned", false}}).value("list").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(!unpinned.value("pinned").toBool(true));
    QCOMPARE(unpinned.value("sortOrder").toInt(), sortA);
    const auto pinnedB = request("PATCH", lists + QLatin1Char('/') + bId,
        {{"revision", listB.value("revision")}, {"pinned", true}}).value("list").toObject();
    QCOMPARE(m_status, 200);
    QVERIFY(pinnedB.value("pinned").toBool());
    reopen();
    bool pinnedPersisted = false;
    for (const QJsonValue &value : request("GET", tasks).value("lists").toArray()) {
        const QJsonObject row = value.toObject();
        if (row.value("id").toString() == bId && row.value("pinned").toBool()) pinnedPersisted = true;
    }
    QVERIFY(pinnedPersisted);

    // 整清单复制命令与非法请求零写入。
    const QJsonObject sourceBefore = [&]() {
        for (const QJsonValue &value : request("GET", tasks).value("lists").toArray())
            if (value.toObject().value("id").toString() == aId) return value.toObject();
        return QJsonObject();
    }();
    const auto activeTask = request("POST", tasks, {{"title", "活动中"}, {"listId", aId}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto doneTask = request("POST", tasks, {{"title", "已完成"}, {"listId", aId}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    request("PATCH", taskPath(doneTask.value("id").toString()),
        {{"revision", doneTask.value("revision")}, {"completed", true}});
    QCOMPARE(m_status, 200);
    const auto noteTask = request("POST", tasks, {{"title", "笔记"}, {"kind", "note"}, {"listId", aId}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    const QJsonObject sourceLatest = [&]() {
        for (const QJsonValue &value : request("GET", tasks).value("lists").toArray())
            if (value.toObject().value("id").toString() == aId) return value.toObject();
        return QJsonObject();
    }();
    const int listsBefore = request("GET", tasks).value("lists").toArray().size();
    const int tasksBefore = request("GET", tasks).value("tasks").toArray().size();
    const QString duplicatePath = lists + QLatin1Char('/') + aId + QStringLiteral("/duplicate");

    request("GET", duplicatePath);
    QCOMPARE(m_status, 405);
    request("POST", lists + QLatin1Char('/') + newUuid() + QStringLiteral("/duplicate"),
        {{"revision", "1"}, {"mode", "active"}});
    QCOMPARE(m_status, 404);
    request("POST", lists + QStringLiteral("/not-a-uuid/duplicate"), {{"revision", "1"}, {"mode", "active"}});
    QCOMPARE(m_status, 404);
    request("POST", lists + QLatin1Char('/') + aId + QStringLiteral("/other"),
        {{"revision", sourceLatest.value("revision")}, {"mode", "active"}});
    QCOMPARE(m_status, 404);
    request("POST", duplicatePath, {});
    QCOMPARE(m_status, 400);
    request("POST", duplicatePath, {{"revision", sourceLatest.value("revision")}});
    QCOMPARE(m_status, 400);
    request("POST", duplicatePath, {{"revision", sourceLatest.value("revision")}, {"mode", "bad"}});
    QCOMPARE(m_status, 400);
    request("POST", duplicatePath, {{"revision", sourceLatest.value("revision")}, {"mode", "active"}, {"extra", 1}});
    QCOMPARE(m_status, 400);
    request("POST", duplicatePath, {{"revision", "999"}, {"mode", "active"}});
    QCOMPARE(m_status, 409);
    request("POST", lists + QLatin1Char('/') + inbox + QStringLiteral("/duplicate"),
        {{"revision", "1"}, {"mode", "active"}});
    QCOMPARE(m_status, 400);
    QCOMPARE(request("GET", tasks).value("lists").toArray().size(), listsBefore);
    QCOMPARE(request("GET", tasks).value("tasks").toArray().size(), tasksBefore);

    QSignalSpy changed(m_api.get(), &WebTaskApi::snapshotChanged);
    const auto result = request("POST", duplicatePath,
        {{"revision", sourceLatest.value("revision")}, {"mode", "active"}});
    QCOMPARE(m_status, 201);
    QVERIFY(!changed.isEmpty());
    const QJsonObject newList = result.value("list").toObject();
    const QString newId = newList.value("id").toString();
    QVERIFY(isUuid(newId) && newId != aId);
    QCOMPARE(newList.value("name").toString(), QStringLiteral("清单A 副本"));
    QCOMPARE(newList.value("folderId").toString(), folderId);
    QCOMPARE(newList.value("icon").toString(), QStringLiteral("🗂"));
    QCOMPARE(newList.value("color").toString(), QStringLiteral("#112233"));
    QCOMPARE(newList.value("sortOrder").toInt(), sourceLatest.value("sortOrder").toInt() + 1);
    QVERIFY(!newList.value("pinned").toBool(true));
    QVERIFY(!newList.value("archived").toBool(true));
    QCOMPARE(newList.value("revision").toString(), QStringLiteral("1"));
    const QJsonObject snapshotOut = result.value("snapshot").toObject();
    QVERIFY(snapshotOut.value("tasks").isArray() && snapshotOut.value("lists").isArray());
    QVERIFY(snapshotOut.value("folders").isArray() && snapshotOut.value("sections").isArray());
    QVERIFY(snapshotOut.value("filters").isArray() && snapshotOut.value("inboxId").isString());
    QCOMPARE(snapshotOut.value("lists").toArray().size(), listsBefore + 1);
    QCOMPARE(snapshotOut.value("tasks").toArray().size(), tasksBefore + 2);
    int activeCopies = 0, completedCopies = 0;
    for (const QJsonValue &value : snapshotOut.value("tasks").toArray()) {
        const QJsonObject task = value.toObject();
        if (task.value("listId").toString() != newId) continue;
        if (task.value("completed").toBool()) ++completedCopies;
        else ++activeCopies;
    }
    QCOMPARE(activeCopies, 2); // 活动任务 + 全部笔记
    QCOMPARE(completedCopies, 0);
    QJsonObject sourceAfter;
    for (const QJsonValue &value : request("GET", tasks).value("lists").toArray())
        if (value.toObject().value("id").toString() == aId) sourceAfter = value.toObject();
    QCOMPARE(sourceAfter, sourceLatest);
    reopen();
    bool foundNew = false;
    for (const QJsonValue &value : request("GET", tasks).value("lists").toArray())
        if (value.toObject().value("id").toString() == newId) foundNew = true;
    QVERIFY(foundNew);
}

void WebTaskApiTests::filterCrudContracts()
{
    const auto initial = request("GET", tasks);
    QCOMPARE(m_status, 200);
    QVERIFY(initial.value("filters").isArray());
    QVERIFY(initial.value("filters").toArray().isEmpty());
    const QString filtersPath = QStringLiteral("/api/v1/filters");
    const QJsonObject badSpec{{"version", 2}, {"mode", "normal"}};
    const QList<QJsonObject> invalidCreates = {
        QJsonObject{},
        QJsonObject{{"name", "只有名字"}},
        QJsonObject{{"spec", QJsonObject{{"version", 1}, {"mode", "normal"}}}},
        QJsonObject{{"name", "x"}, {"spec", "不是对象"}},
        QJsonObject{{"name", "x"}, {"spec", QJsonObject{}}},
        QJsonObject{{"name", "   "}, {"spec", QJsonObject{{"version", 1}, {"mode", "normal"}}}},
        QJsonObject{{"name", QString(65, QLatin1Char('x'))}, {"spec", QJsonObject{{"version", 1}, {"mode", "normal"}}}},
        QJsonObject{{"name", "坏\n名"}, {"spec", QJsonObject{{"version", 1}, {"mode", "normal"}}}},
        QJsonObject{{"name", "x"}, {"spec", badSpec}},
        QJsonObject{{"name", "x"}, {"spec", QJsonObject{{"version", 1}, {"mode", "normal"}}}, {"extra", 1}}
    };
    for (const QJsonObject &body : invalidCreates) {
        request("POST", filtersPath, body);
        QCOMPARE(m_status, 400);
    }
    QVERIFY(request("GET", tasks).value("filters").toArray().isEmpty());
    request("GET", filtersPath);
    QCOMPARE(m_status, 405);
    request("PATCH", filtersPath, {});
    QCOMPARE(m_status, 405);
    request("DELETE", filtersPath, {});
    QCOMPARE(m_status, 405);

    const QJsonObject rawNormal{{"version", 1}, {"mode", "normal"}, {"keyword", "  报表  "},
        {"tags", QJsonArray{"A", "a", "B"}}, {"listIds", QJsonArray{"list-1", "list-1"}}};
    const auto created = request("POST", filtersPath, {{"name", "  我的筛选  "}, {"spec", rawNormal}});
    QCOMPARE(m_status, 201);
    const QJsonObject f1 = created.value("filter").toObject();
    const QString id1 = f1.value("id").toString();
    QVERIFY(isUuid(id1));
    QCOMPARE(f1.value("name").toString(), QStringLiteral("我的筛选"));
    QCOMPARE(f1.value("revision").toString(), QStringLiteral("1"));
    QCOMPARE(f1.value("sortOrder").toInt(), 0);
    const QJsonObject spec1 = f1.value("spec").toObject();
    QCOMPARE(spec1.value("version").toInt(), 1);
    QCOMPARE(spec1.value("mode").toString(), QStringLiteral("normal"));
    QCOMPARE(spec1.value("listIds").toArray().size(), 1);
    QCOMPARE(spec1.value("listIds").toArray().first().toString(), QStringLiteral("list-1"));
    QCOMPARE(spec1.value("tags").toArray().size(), 2);
    QCOMPARE(spec1.value("date").toString(), QStringLiteral("any"));
    QCOMPARE(spec1.value("startDate").toString(), QString());
    QCOMPARE(spec1.value("endDate").toString(), QString());
    QVERIFY(spec1.value("priorities").toArray().isEmpty());
    QVERIFY(spec1.value("kinds").toArray().isEmpty());
    QCOMPARE(spec1.value("status").toString(), QStringLiteral("any"));
    QCOMPARE(spec1.value("keyword").toString(), QStringLiteral("报表"));
    const QString storedSpec = scalar(QStringLiteral("SELECT spec_json FROM view_defs WHERE id='%1'").arg(id1)).toString();
    QString normalizedStored, normalizeError;
    QVERIFY2(filterspec::normalizeJson(storedSpec, &normalizedStored, &normalizeError), qPrintable(normalizeError));
    QCOMPARE(storedSpec, normalizedStored);

    const QJsonObject rawAdvanced{{"version", 1}, {"mode", "advanced"}, {"root", QJsonObject{
        {"op", "and"}, {"children", QJsonArray{
            QJsonObject{{"field", "text"}, {"operator", "contains"}, {"value", "  报告  "}},
            QJsonObject{{"field", "priority"}, {"operator", "in"}, {"value", QJsonArray{1, 1, 2}}}
        }}}}};
    const auto created2 = request("POST", filtersPath, {{"name", "高级"}, {"spec", rawAdvanced}});
    QCOMPARE(m_status, 201);
    const QJsonObject f2 = created2.value("filter").toObject();
    const QString id2 = f2.value("id").toString();
    QVERIFY(isUuid(id2) && id2 != id1);
    QCOMPARE(f2.value("sortOrder").toInt(), 1);
    const QJsonObject spec2 = f2.value("spec").toObject();
    QCOMPARE(spec2.value("mode").toString(), QStringLiteral("advanced"));
    const QJsonObject root2 = spec2.value("root").toObject();
    QCOMPARE(root2.value("op").toString(), QStringLiteral("and"));
    QCOMPARE(root2.value("children").toArray().size(), 2);
    const QJsonObject firstCondition = root2.value("children").toArray().at(0).toObject();
    QVERIFY(!firstCondition.value("id").toString().isEmpty());
    QCOMPARE(firstCondition.value("value").toString(), QStringLiteral("报告"));
    const QJsonObject secondCondition = root2.value("children").toArray().at(1).toObject();
    QCOMPARE(secondCondition.value("value").toArray().size(), 2);

    auto snapshotFilters = [&]() { return request("GET", tasks).value("filters").toArray(); };
    QJsonArray filtersNow = snapshotFilters();
    QCOMPARE(filtersNow.size(), 2);
    QCOMPARE(filtersNow.at(0).toObject().value("id").toString(), id1);
    QCOMPARE(filtersNow.at(1).toObject().value("id").toString(), id2);
    QCOMPARE(QJsonDocument(filtersNow.at(1).toObject().value("spec").toObject()).toJson(QJsonDocument::Compact),
             QJsonDocument(spec2).toJson(QJsonDocument::Compact));

    // 旧的非 FilterSpec view_defs 保留在库内，但不进入快照 filters，也不能作为 PATCH/DELETE 目标。
    const QString legacy = newUuid();
    {
        QSqlQuery query(Database::instance().connection());
        query.prepare(QStringLiteral("INSERT INTO view_defs(id,name,spec_json,sort_order,created_at_utc_ms,updated_at_utc_ms,revision,server_revision) "
                                     "VALUES(?,?,?,?,?,?,?,?)"));
        query.addBindValue(legacy); query.addBindValue(QStringLiteral("旧视图"));
        query.addBindValue(QStringLiteral("{\"scope\":\"all\"}")); query.addBindValue(5);
        query.addBindValue(1); query.addBindValue(1); query.addBindValue(2); query.addBindValue(1);
        QVERIFY(query.exec());
    }
    QVERIFY(m_store->load());
    QCOMPARE(snapshotFilters().size(), 2);
    request("PATCH", filtersPath + QLatin1Char('/') + legacy, {{"revision", "2"}, {"name", "旧改"}});
    QCOMPARE(m_status, 404);
    request("DELETE", filtersPath + QLatin1Char('/') + legacy, {{"revision", "2"}});
    QCOMPARE(m_status, 404);
    QCOMPARE(scalar(QStringLiteral("SELECT spec_json FROM view_defs WHERE id='%1'").arg(legacy)).toString(),
             QStringLiteral("{\"scope\":\"all\"}"));

    const QString f1Path = filtersPath + QLatin1Char('/') + id1;
    request("GET", f1Path);
    QCOMPARE(m_status, 405);
    request("POST", f1Path, {{"revision", "1"}, {"name", "x"}});
    QCOMPARE(m_status, 405);
    request("PATCH", f1Path, {});
    QCOMPARE(m_status, 400);
    request("PATCH", f1Path, {{"revision", "1"}});
    QCOMPARE(m_status, 400);
    request("PATCH", f1Path, {{"revision", "1"}, {"extra", 1}});
    QCOMPARE(m_status, 400);
    request("PATCH", f1Path, {{"revision", "1"}, {"name", "   "}});
    QCOMPARE(m_status, 400);
    request("PATCH", f1Path, {{"revision", "1"}, {"name", QString(65, QLatin1Char('x'))}});
    QCOMPARE(m_status, 400);
    request("PATCH", f1Path, {{"revision", "1"}, {"spec", "x"}});
    QCOMPARE(m_status, 400);
    request("PATCH", f1Path, {{"revision", "1"}, {"spec", badSpec}});
    QCOMPARE(m_status, 400);
    request("PATCH", f1Path, {{"revision", "999"}, {"name", "改名"}});
    QCOMPARE(m_status, 409);
    QCOMPARE(snapshotFilters().at(0).toObject().value("name").toString(), QStringLiteral("我的筛选"));
    QCOMPARE(scalar(QStringLiteral("SELECT revision FROM view_defs WHERE id='%1'").arg(id1)).toLongLong(), qint64(1));

    QJsonObject updatedSpec = rawNormal;
    updatedSpec.insert(QStringLiteral("keyword"), QStringLiteral("  新词  "));
    const auto updatedResult = request("PATCH", f1Path,
        {{"revision", "1"}, {"name", "  新名字  "}, {"spec", updatedSpec}});
    QCOMPARE(m_status, 200);
    const QJsonObject updated = updatedResult.value("filter").toObject();
    QCOMPARE(updated.value("name").toString(), QStringLiteral("新名字"));
    QCOMPARE(updated.value("revision").toString(), QStringLiteral("2"));
    QCOMPARE(updated.value("sortOrder").toInt(), 0);
    QCOMPARE(updated.value("spec").toObject().value("keyword").toString(), QStringLiteral("新词"));
    request("PATCH", f1Path, {{"revision", "1"}, {"name", "过期"}});
    QCOMPARE(m_status, 409);

    request("DELETE", f1Path, {{"revision", "2"}, {"extra", 1}});
    QCOMPARE(m_status, 400);
    request("DELETE", f1Path, {{"revision", "1"}});
    QCOMPARE(m_status, 409);
    request("DELETE", f1Path, {});
    QCOMPARE(m_status, 400);
    const auto deleted = request("DELETE", f1Path, {{"revision", "2"}});
    QCOMPARE(m_status, 200);
    QVERIFY(deleted.value("tasks").isArray() && deleted.value("lists").isArray());
    QVERIFY(deleted.value("folders").isArray() && deleted.value("sections").isArray());
    QVERIFY(deleted.value("inboxId").isString());
    const QJsonArray afterDelete = deleted.value("filters").toArray();
    QCOMPARE(afterDelete.size(), 1);
    QCOMPARE(afterDelete.at(0).toObject().value("id").toString(), id2);
    request("DELETE", f1Path, {{"revision", "2"}});
    QCOMPARE(m_status, 404);
    request("PATCH", filtersPath + QLatin1Char('/') + newUuid(), {{"revision", "1"}, {"name", "x"}});
    QCOMPARE(m_status, 404);
    request("PATCH", filtersPath + QStringLiteral("/not-a-uuid"), {{"revision", "1"}, {"name", "x"}});
    QCOMPARE(m_status, 404);
    request("DELETE", filtersPath + QLatin1Char('/') + newUuid(), {{"revision", "1"}});
    QCOMPARE(m_status, 404);
    request("GET", filtersPath + QLatin1Char('/') + id2);
    QCOMPARE(m_status, 405);
    request("PUT", filtersPath, {{"name", "x"}});
    QCOMPARE(m_status, 405);
    request("POST", filtersPath + QLatin1Char('/') + id2, {{"revision", "1"}});
    QCOMPARE(m_status, 405);
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM view_defs")).toInt(), 2); // id2 + legacy
}

void WebTaskApiTests::attachmentUploadAndSnapshot()
{
    const auto created = request("POST", tasks, {{"title", QStringLiteral("上传附件")}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString id = created.value("id").toString();
    const QString firstRevision = created.value("revision").toString();
    QVERIFY(created.value("attachments").isArray());
    QVERIFY(created.value("attachments").toArray().isEmpty());

    const QByteArray xlsxBytes = QByteArray("PK\x03\x04", 4) + QByteArray("web-xlsx-payload");
    const QJsonObject uploaded = uploadName(id, xlsxBytes, QStringLiteral("季度报表.xlsx"), firstRevision);
    QCOMPARE(m_status, 201);
    const QJsonObject task = uploaded.value("task").toObject();
    QCOMPARE(task.value("id").toString(), id);
    QCOMPARE(task.value("revision").toString(), QString::number(firstRevision.toLongLong() + 1));
    const QJsonArray attachments = task.value("attachments").toArray();
    QCOMPARE(attachments.size(), 1);
    const QJsonObject attachment = attachments.first().toObject();
    const QString attachmentId = attachment.value("id").toString();
    QVERIFY(isUuid(attachmentId));
    QCOMPARE(attachment.value("originalName").toString(), QStringLiteral("季度报表.xlsx"));
    QCOMPARE(attachment.value("mime").toString(),
             QStringLiteral("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"));
    QCOMPARE(attachment.value("size").toInt(), xlsxBytes.size());
    QVERIFY(!attachment.value("isImage").toBool(true));
    QCOMPARE(attachment.value("localState").toString(), QStringLiteral("available"));
    QVERIFY(attachment.value("createdAtUtcMs").isDouble());
    QVERIFY(attachment.value("createdAtUtcMs").toDouble() > 0);
    QCOMPARE(attachment.value("sortOrder").toInt(), 0);
    QStringList keys = attachment.keys();
    keys.sort();
    QStringList expectedKeys = {QStringLiteral("createdAtUtcMs"), QStringLiteral("id"),
        QStringLiteral("isImage"), QStringLiteral("localState"), QStringLiteral("mime"),
        QStringLiteral("originalName"), QStringLiteral("sortOrder"), QStringLiteral("size")};
    expectedKeys.sort();
    QCOMPARE(keys, expectedKeys);

    QCOMPARE(snapshotTask(id), task);
    const QVector<Attachment> stored = m_store->attachments(id);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.first().sha256, AttachmentStore::sha256(xlsxBytes));
    QCOMPARE(stored.first().entityId, id);
    const QString managedPath = m_store->attachmentFilePath(stored.first());
    QVERIFY(managedPath.endsWith(QStringLiteral("_xlsx")));
    QVERIFY(QFile::exists(managedPath));
    QFile managed(managedPath);
    QVERIFY(managed.open(QIODevice::ReadOnly));
    QCOMPARE(managed.readAll(), xlsxBytes);

    reopen();
    QCOMPARE(snapshotTask(id), task);
    for (const QJsonValue &row : request("GET", tasks).value("tasks").toArray())
        QVERIFY(row.toObject().value("attachments").isArray());

    const QString secondRevision = task.value("revision").toString();
    const QJsonObject uploadedSecond = uploadName(id, xlsxBytes, QStringLiteral("宏报表.xlsm"), secondRevision);
    QCOMPARE(m_status, 201);
    const QJsonObject secondTask = uploadedSecond.value("task").toObject();
    QCOMPARE(secondTask.value("revision").toString(), QString::number(secondRevision.toLongLong() + 1));
    const QJsonArray secondAttachments = secondTask.value("attachments").toArray();
    QCOMPARE(secondAttachments.size(), 2);
    QCOMPARE(secondAttachments.at(0).toObject().value("id").toString(), attachmentId);
    QCOMPARE(secondAttachments.at(0).toObject().value("sortOrder").toInt(), 0);
    const QJsonObject secondAttachment = secondAttachments.at(1).toObject();
    QCOMPARE(secondAttachment.value("originalName").toString(), QStringLiteral("宏报表.xlsm"));
    QCOMPARE(secondAttachment.value("mime").toString(),
             QStringLiteral("application/vnd.ms-excel.sheet.macroenabled.12"));
    QCOMPARE(secondAttachment.value("sortOrder").toInt(), 1);
    QVERIFY(QFile::exists(QDir(m_dir->filePath(QStringLiteral("attachments")))
        .filePath(secondAttachment.value("id").toString() + QStringLiteral("_xlsm"))));
    QCOMPARE(snapshotTask(id), secondTask);

    const QString thirdRevision = secondTask.value("revision").toString();
    const QJsonObject uploadedZip = uploadName(id, xlsxBytes, QStringLiteral("原始压缩包.zip"), thirdRevision);
    QCOMPARE(m_status, 201);
    const QJsonObject zipTask = uploadedZip.value("task").toObject();
    QCOMPARE(zipTask.value("attachments").toArray().size(), 3);
    const QJsonObject zipAttachment = zipTask.value("attachments").toArray().at(2).toObject();
    QCOMPARE(zipAttachment.value("mime").toString(), QStringLiteral("application/zip"));
    QVERIFY(QFile::exists(QDir(m_dir->filePath(QStringLiteral("attachments")))
        .filePath(zipAttachment.value("id").toString() + QStringLiteral("_zip"))));
    QCOMPARE(snapshotTask(id), zipTask);

    const QString fourthRevision = zipTask.value("revision").toString();
    const auto completed = request("PATCH", taskPath(id), {{"revision", fourthRevision}, {"completed", true}});
    QCOMPARE(m_status, 200);
    const QString completedRevision = completed.value("task").toObject().value("revision").toString();
    const QJsonObject completedUpload = uploadName(id, QByteArray("done"), QStringLiteral("完成.txt"), completedRevision);
    QCOMPARE(m_status, 201);
    QCOMPARE(completedUpload.value("task").toObject().value("attachments").toArray().size(), 4);

    const auto note = request("POST", tasks, {{"title", QStringLiteral("笔记附件")}, {"kind", QStringLiteral("note")}})
        .value("task").toObject();
    QCOMPARE(m_status, 201);
    const QJsonObject noteUpload = uploadName(note.value("id").toString(), QByteArray("note"),
                                              QStringLiteral("笔记.txt"), note.value("revision").toString());
    QCOMPARE(m_status, 201);
    QCOMPARE(noteUpload.value("task").toObject().value("attachments").toArray().size(), 1);
}

void WebTaskApiTests::attachmentUploadValidation()
{
    const auto created = request("POST", tasks, {{"title", QStringLiteral("上传校验")}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString id = created.value("id").toString();
    const QString revision = created.value("revision").toString();
    const QByteArray validBody("payload");
    const QString validName = QStringLiteral("校验.txt");
    const QByteArray validEncoded = validName.toUtf8().toBase64();
    const int dbBefore = scalar(QStringLiteral("SELECT COUNT(*) FROM attachments")).toInt();
    const int filesBefore = attachmentFileCount();
    const qint64 revisionBefore = scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(id)).toLongLong();

    const auto expectRejected = [&](const QString &task, const QByteArray &body, const QByteArray &encoded,
                                    const QByteArray &revisionBytes, int expectedStatus) {
        const QJsonObject result = upload(task, body, encoded, revisionBytes);
        QCOMPARE(m_status, expectedStatus);
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
        QVERIFY(!result.contains(QStringLiteral("task")));
        QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM attachments")).toInt(), dbBefore);
        QCOMPARE(attachmentFileCount(), filesBefore);
        QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(id)).toLongLong(), revisionBefore);
    };

    const QList<QByteArray> badBase64 = {
        QByteArray(), QByteArray("*"), QByteArray("===="), QByteArray("AAAA="),
        validEncoded.left(validEncoded.size() - 1), QByteArray("Zh=="),
        QByteArray("5rWL\n6K+VbS50eHQ="), validEncoded + QByteArray("!"),
        QByteArray("\xE4\xB8\xAD", 3), QByteArray(4097, 'A')
    };
    for (const QByteArray &encoded : badBase64)
        expectRejected(id, validBody, encoded, revision.toUtf8(), 400);

    const QList<QByteArray> badUtf8 = {
        QByteArray("\xff", 1), QByteArray("\xff\xfe", 2), QByteArray("\xc0\xaf", 2),
        QByteArray("\xe4\xb8", 2), QByteArray("\xed\xa0\x80", 3),
        QByteArray("\xf4\x90\x80\x80", 4), QByteArray("a\0b", 3)
    };
    for (const QByteArray &bytes : badUtf8)
        expectRejected(id, validBody, bytes.toBase64(), revision.toUtf8(), 400);

    const QStringList dangerousNames = {
        QString(), QStringLiteral("."), QStringLiteral(".."),
        QStringLiteral("目录/文件.txt"), QStringLiteral("目录\\文件.txt"),
        QStringLiteral("a\nb.txt"), QStringLiteral("a\rb.txt"),
        QStringLiteral("a") + QChar(QChar::Null) + QStringLiteral("b.txt"),
        QString(513, QLatin1Char('a')) + QStringLiteral(".txt"), QStringLiteral("   ")
    };
    for (const QString &name : dangerousNames)
        expectRejected(id, validBody, name.toUtf8().toBase64(), revision.toUtf8(), 400);

    const QList<QByteArray> badRevisions = {
        QByteArray(), QByteArray("0"), QByteArray("-1"), QByteArray("+1"),
        QByteArray("01"), QByteArray("1.0"), QByteArray(" 1"), QByteArray("1 "),
        QByteArray("abc"), QByteArray("999999999999999999999999"), QByteArray(33, '1')
    };
    for (const QByteArray &badRevision : badRevisions)
        expectRejected(id, validBody, validEncoded, badRevision, 400);

    expectRejected(id, validBody, validEncoded, QString::number(revision.toLongLong() + 1).toUtf8(), 409);
    expectRejected(id, QByteArray(), validEncoded, revision.toUtf8(), 400);
    const QByteArray overLimit(static_cast<int>(attachmentcodec::kMaximumAttachmentBytes + 1), 'x');
    expectRejected(id, overLimit, validEncoded, revision.toUtf8(), 413);

    const auto expectPathRejected = [&](const QString &path, int expectedStatus) {
        const QJsonObject result = uploadAt(path, validBody, validEncoded, revision.toUtf8());
        QCOMPARE(m_status, expectedStatus);
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
        QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM attachments")).toInt(), dbBefore);
        QCOMPARE(attachmentFileCount(), filesBefore);
        QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(id)).toLongLong(), revisionBefore);
    };
    expectPathRejected(QStringLiteral("/api/v1/tasks/not-a-uuid/attachments"), 404);
    expectPathRejected(taskPath(id) + QStringLiteral("/attachments/extra"), 404);
    expectPathRejected(taskPath(id), 404);
    expectPathRejected(taskPath(newUuid()) + QStringLiteral("/attachments"), 404);
    expectRejected(newUuid(), validBody, validEncoded, revision.toUtf8(), 404);

    const auto trashedTask = request("POST", tasks, {{"title", QStringLiteral("回收站上传")}}).value("task").toObject();
    const QString trashedId = trashedTask.value("id").toString();
    const auto trashed = request("PATCH", taskPath(trashedId),
        {{"revision", trashedTask.value("revision")}, {"deleted", true}});
    QCOMPARE(m_status, 200);
    const QString trashedRevision = trashed.value("task").toObject().value("revision").toString();
    const int trashedDb = scalar(QStringLiteral("SELECT COUNT(*) FROM attachments")).toInt();
    const int trashedFiles = attachmentFileCount();
    const QJsonObject trashedResult = uploadName(trashedId, validBody, QStringLiteral("删除.txt"), trashedRevision);
    QCOMPARE(m_status, 409);
    QVERIFY(!trashedResult.value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM attachments")).toInt(), trashedDb);
    QCOMPARE(attachmentFileCount(), trashedFiles);
    QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(trashedId)).toLongLong(),
             trashedRevision.toLongLong());

    const auto list = request("POST", lists, {{"name", QStringLiteral("归档上传清单")}}).value("list").toObject();
    QCOMPARE(m_status, 201);
    const QString listId = list.value("id").toString();
    const auto archivedTask = request("POST", tasks,
        {{"title", QStringLiteral("归档上传任务")}, {"listId", listId}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    request("PATCH", lists + QLatin1Char('/') + listId,
            {{"revision", list.value("revision")}, {"archived", true}});
    QCOMPARE(m_status, 200);
    const QString archivedRevision = archivedTask.value("revision").toString();
    const int archivedDb = scalar(QStringLiteral("SELECT COUNT(*) FROM attachments")).toInt();
    const int archivedFiles = attachmentFileCount();
    const QJsonObject archivedResult = uploadName(archivedTask.value("id").toString(), validBody,
                                                  QStringLiteral("归档.txt"), archivedRevision);
    QCOMPARE(m_status, 409);
    QVERIFY(!archivedResult.value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM attachments")).toInt(), archivedDb);
    QCOMPARE(attachmentFileCount(), archivedFiles);
    QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'")
                        .arg(archivedTask.value("id").toString())).toLongLong(),
             archivedRevision.toLongLong());

    const QByteArray maxBytes(static_cast<int>(attachmentcodec::kMaximumAttachmentBytes), 'z');
    const QJsonObject accepted = uploadName(id, maxBytes, QStringLiteral("上限.bin"), revision);
    QCOMPARE(m_status, 201);
    const QJsonObject maxAttachment = accepted.value("task").toObject().value("attachments").toArray()
        .first().toObject();
    QCOMPARE(maxAttachment.value("size").toInt(), static_cast<int>(attachmentcodec::kMaximumAttachmentBytes));
    QCOMPARE(maxAttachment.value("mime").toString(), QStringLiteral("application/octet-stream"));
    QVERIFY(QFile::exists(QDir(m_dir->filePath(QStringLiteral("attachments")))
        .filePath(maxAttachment.value("id").toString() + QStringLiteral("_bin"))));
}

void WebTaskApiTests::attachmentOpenCommand()
{
    const auto taskA = request("POST", tasks, {{"title", QStringLiteral("打开 A")}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const auto taskB = request("POST", tasks, {{"title", QStringLiteral("打开 B")}}).value("task").toObject();
    QCOMPARE(m_status, 201);
    const QString idA = taskA.value("id").toString();
    const QString idB = taskB.value("id").toString();
    const QByteArray bytes = QByteArray("PK\x03\x04", 4) + QByteArray("open-payload");
    const QJsonObject uploaded = uploadName(idA, bytes, QStringLiteral("打开.xlsx"),
                                            taskA.value("revision").toString());
    QCOMPARE(m_status, 201);
    const QJsonObject afterUpload = uploaded.value("task").toObject();
    const QString revision = afterUpload.value("revision").toString();
    const QJsonObject attachment = afterUpload.value("attachments").toArray().first().toObject();
    const QString attachmentId = attachment.value("id").toString();
    QVERIFY(isUuid(attachmentId));
    const QString openPath = taskPath(idA) + QStringLiteral("/attachments/") + attachmentId
        + QStringLiteral("/open");

    QStringList openedPaths;
    m_store->setAttachmentOpener([&openedPaths](const QString &path) { openedPaths.append(path); return true; });

    request("GET", openPath);
    QCOMPARE(m_status, 405);
    QVERIFY(openedPaths.isEmpty());
    const QList<QJsonObject> badBodies = {
        QJsonObject{},
        QJsonObject{{"revision", static_cast<double>(revision.toLongLong())}},
        QJsonObject{{"revision", revision}, {"path", QStringLiteral("/tmp/evil")}},
        QJsonObject{{"revision", revision}, {"extra", true}}
    };
    for (const QJsonObject &body : badBodies) {
        request("POST", openPath, body);
        QCOMPARE(m_status, 400);
    }
    QVERIFY(openedPaths.isEmpty());
    request("POST", openPath, {{"revision", taskA.value("revision")}});
    QCOMPARE(m_status, 409);
    request("POST", taskPath(idB) + QStringLiteral("/attachments/") + attachmentId + QStringLiteral("/open"),
            {{"revision", taskB.value("revision")}});
    QCOMPARE(m_status, 404);
    request("POST", taskPath(idA) + QStringLiteral("/attachments/") + newUuid() + QStringLiteral("/open"),
            {{"revision", revision}});
    QCOMPARE(m_status, 404);
    request("POST", taskPath(idA) + QStringLiteral("/attachments/not-a-uuid/open"),
            {{"revision", revision}});
    QCOMPARE(m_status, 404);
    QVERIFY(openedPaths.isEmpty());
    QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(idA)).toLongLong(),
             revision.toLongLong());

    const QJsonObject opened = request("POST", openPath, {{"revision", revision}});
    QCOMPARE(m_status, 200);
    QCOMPARE(opened, (QJsonObject{{QStringLiteral("ok"), true}}));
    QCOMPARE(openedPaths.size(), 1);
    const QString openedPath = openedPaths.first();
    QCOMPARE(openedPath, m_store->attachmentFilePath(m_store->attachments(idA).first()));
    QVERIFY(openedPath.endsWith(QStringLiteral("_xlsx")));
    QVERIFY(QFile::exists(openedPath));
    QFile file(openedPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), bytes);
    file.close();
    QCOMPARE(scalar(QStringLiteral("SELECT revision FROM entities WHERE id='%1'").arg(idA)).toLongLong(),
             revision.toLongLong());

    QVERIFY(QFile::remove(openedPath));
    const QJsonObject failed = request("POST", openPath, {{"revision", revision}});
    QCOMPARE(m_status, 409);
    QVERIFY(!failed.contains(QStringLiteral("task")));
    const QString error = failed.value(QStringLiteral("error")).toString();
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(m_dir->path()));
    QVERIFY(!error.contains(attachmentId));
    QVERIFY(!error.contains(QStringLiteral(".xlsx")));
    QVERIFY(!error.contains(QStringLiteral("attachments")));
    QCOMPARE(openedPaths.size(), 1);
    QCOMPARE(snapshotTask(idA).value("attachments").toArray().first().toObject()
                 .value("localState").toString(), QStringLiteral("missing"));
}

QTEST_GUILESS_MAIN(WebTaskApiTests)
#include "tst_webtaskapi.moc"
