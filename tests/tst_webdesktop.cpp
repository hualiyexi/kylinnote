#include <QtTest/QtTest>

#include "Common.h"
#include "app/KylinListApp.h"
#include "app/NoteManager.h"
#include "app/ReminderScheduler.h"
#include "app/Settings.h"
#include "app/TaskStore.h"
#include "db/Database.h"
#include "localweb/LocalWebServer.h"
#include "ui/MarkdownEditor.h"
#include "ui/NoteWidget.h"
#include "ui/ReminderPopup.h"

#include <QApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QUrlQuery>

using namespace kl;

namespace {

struct Response {
    int status;
    QJsonObject body;
};

QList<ReminderPopup *> visibleReminders()
{
    QList<ReminderPopup *> result;
    for (QWidget *window : QApplication::topLevelWidgets()) {
        auto *popup = qobject_cast<ReminderPopup *>(window);
        if (popup && popup->isVisible()) result.append(popup);
    }
    return result;
}

QJsonObject reminderAt(const QJsonObject &task, const QDateTime &time)
{
    for (const auto &value : task.value("reminders").toArray()) {
        const auto row = value.toObject();
        if (row.value("triggerAtUtcMs").toDouble() == double(time.toMSecsSinceEpoch())) return row;
    }
    return {};
}

} // namespace

class WebDesktopTest : public QObject
{
    Q_OBJECT
private slots:
    void webTasksUseNativeNotesAndReminders()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(qputenv("KYLINLIST_DATA_DIR", dir.path().toUtf8()));
        QVERIFY(databasePath() == dir.filePath("kylinlist.db"));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.filePath("settings"));
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, dir.filePath("system"));
        Settings::instance().setUpdateBaseUrl(QString());
        qApp->setQuitOnLastWindowClosed(false);

        KylinListApp app;
        QString error;
        QVERIFY2(app.init(&error, true, true), qPrintable(error));
        QVERIFY(Database::instance().path() == dir.filePath("kylinlist.db"));
        auto *server = app.findChild<LocalWebServer *>();
        auto *notes = app.findChild<NoteManager *>();
        auto *scheduler = app.findChild<ReminderScheduler *>();
        QVERIFY(server && notes && scheduler);
        auto *storeForAck = app.findChild<TaskStore *>();
        QVERIFY(storeForAck);

        // Keep the fragment out of request URLs and test diagnostics. Use only
        // the app's listener, without proxy lookup, redirects or a browser.
        const auto launch = server->launchUrl();
        QVERIFY(launch.scheme() == "http" && launch.host() == "127.0.0.1" && launch.port() > 0);
        const auto origin = "http://" + launch.authority().toLatin1();
        auto token = QUrlQuery(launch.fragment()).queryItemValue("token").toLatin1();
        QVERIFY(!token.isEmpty());
        QNetworkAccessManager http;
        http.setProxy(QNetworkProxy::NoProxy);
        const auto request = [&](const QByteArray &method, const QString &path, const QJsonObject &body) {
            QUrl url = QUrl::fromEncoded(origin);
            url.setPath(path);
            QNetworkRequest req(url);
            req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
            req.setRawHeader("Authorization", "Bearer " + token);
            QNetworkReply *reply;
            if (method == "GET") {
                reply = http.get(req);
            } else {
                req.setRawHeader("Origin", origin);
                req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
                const auto data = QJsonDocument(body).toJson(QJsonDocument::Compact);
                reply = method == "POST" ? http.post(req, data) : http.put(req, data);
            }
            QEventLoop loop;
            connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QTimer::singleShot(5000, &loop, &QEventLoop::quit);
            if (!reply->isFinished()) loop.exec();
            if (!reply->isFinished()) reply->abort();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto result = QJsonDocument::fromJson(reply->readAll()).object();
            reply->deleteLater();
            return Response{status, result};
        };

        const QString tasks = QStringLiteral("/api/v1/tasks");
        const auto isolatedSettings = request("GET", QStringLiteral("/api/v1/settings"), {});
        QCOMPARE(isolatedSettings.status, 200);
        const auto preferences = isolatedSettings.body.value("settings").toObject();
        QVERIFY(!preferences.value("autostart").toBool(true));
        QVERIFY(!preferences.value("autostartWritable").toBool(true));
        QCOMPARE(request("PUT", QStringLiteral("/api/v1/settings"), {{"autostart", true}}).status, 409);
        QCOMPARE(request("PUT", QStringLiteral("/api/v1/settings"), {{"autostart", 1}}).status, 400);
        const auto display = request("PUT", QStringLiteral("/api/v1/settings"),
            {{"showCompleted", true}, {"showDetails", true}, {"sidebarHidden", true}, {"calendarWeeks", 6}});
        QCOMPARE(display.status, 200);
        QVERIFY(display.body.value("settings").toObject().value("showCompleted").toBool());
        QVERIFY(Settings::instance().showCompleted());
        QVERIFY(Settings::instance().showDetails());
        QVERIFY(Settings::instance().sidebarHidden());
        QCOMPARE(Settings::instance().calendarWeeks(), 6);
        QVERIFY(!display.body.value("settings").toObject().value("autostartWritable").toBool(true));
        const QString title = QStringLiteral("核对离线清单");
        const auto created = request("POST", tasks, {{"title", title}});
        QCOMPARE(created.status, 201);
        const auto id = created.body.value("task").toObject().value("id").toString();
        QVERIFY(isUuid(id));
        const QString taskPath = tasks + '/' + id;
        const auto snapshot = [&]() -> QJsonObject {
            const auto response = request("GET", tasks, {});
            if (response.status != 200) return {};
            for (const auto &value : response.body.value("tasks").toArray()) {
                const auto task = value.toObject();
                if (task.value("id").toString() == id) return task;
            }
            return {};
        };
        const auto snapshotById = [&](const QString &targetId) -> QJsonObject {
            const auto response = request("GET", tasks, {});
            if (response.status != 200) return {};
            for (const auto &value : response.body.value("tasks").toArray()) {
                const auto task = value.toObject();
                if (task.value("id").toString() == targetId) return task;
            }
            return {};
        };
        const auto initial = snapshot();
        QCOMPARE(initial.value("title").toString(), title);
        QVERIFY(!initial.value("desktopOpen").toBool(true));
        QVERIFY(notes->isEmpty());

        const auto pinned = request("PUT", taskPath + "/desktop-note", {{"open", true}});
        QCOMPARE(pinned.status, 200);
        QVERIFY(pinned.body.value("task").toObject().value("desktopOpen").toBool());
        QCOMPARE(notes->count(), 1);
        QPointer<NoteWidget> note = notes->note(id);
        QVERIFY(note && note->isWindow() && note->isVisible());
        QCOMPARE(note->snapshot().title, title);
        QVERIFY(snapshot().value("desktopOpen").toBool());

        // Close the native editor before its autosave fires. The next web
        // snapshot must contain the edit but no longer show a desktop note.
        const QString text = QStringLiteral("便签窗口中输入的最后一行");
        note->focusEditor();
        auto *editor = note->findChild<MarkdownEditor *>();
        QVERIFY(editor);
        editor->textEditor()->setPlainText(text);
        QVERIFY(note->descriptionDirty());
        note->close();
        QTRY_VERIFY(!note);
        QVERIFY(notes->isEmpty());
        const auto edited = snapshot();
        QCOMPARE(edited.value("body").toString(), text);
        QVERIFY(!edited.value("desktopOpen").toBool(true));
        QVERIFY(!edited.value("deleted").toBool(true));

        // Two real schedules let us test dismiss and open independently without
        // bypassing the persistent delivery claim or waiting for wall time.
        const auto first = QDateTime::currentDateTimeUtc().addSecs(3600);
        const auto second = first.addSecs(600);
        QSignalSpy triggered(scheduler, &ReminderScheduler::reminderTriggered);
        for (const auto &time : {first, second}) {
            const auto result = request("POST", taskPath + "/reminders",
                                        {{"triggerAtUtcMs", double(time.toMSecsSinceEpoch())}});
            QCOMPARE(result.status, 201);
        }
        const auto scheduled = snapshot();
        QCOMPARE(scheduled.value("reminders").toArray().size(), 2);
        const auto firstId = reminderAt(scheduled, first).value("id").toString();
        const auto secondId = reminderAt(scheduled, second).value("id").toString();
        QVERIFY(isUuid(firstId) && isUuid(secondId) && firstId != secondId);
        scheduler->checkDue(first.addMSecs(-1));
        QCOMPARE(triggered.count(), 0);
        QVERIFY(visibleReminders().isEmpty());

        scheduler->checkDue(first);
        scheduler->checkDue(first.addSecs(1));
        QCOMPARE(triggered.count(), 1);
        QCOMPARE(triggered.at(0).at(0).toString(), id);
        QCOMPARE(triggered.at(0).at(1).toString(), firstId);
        QCOMPARE(visibleReminders().size(), 1);
        QPointer<ReminderPopup> popup = visibleReminders().first();
        QVERIFY(popup->isWindow() && !popup->parentWidget());
        QVERIFY(popup->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        QCOMPARE(popup->entityId(), id);
        QCOMPARE(popup->reminderId(), firstId);
        const auto delivered = snapshot();
        QVERIFY(reminderAt(delivered, first).value("delivered").toBool());
        QVERIFY(!reminderAt(delivered, second).value("delivered").toBool(true));
        auto *dismiss = popup->findChild<QToolButton *>(QStringLiteral("ReminderDismissButton"));
        QVERIFY(dismiss);
        dismiss->click();
        QTRY_VERIFY(!popup);
        {
            QSqlQuery ack(Database::instance().connection());
            ack.prepare(QStringLiteral("SELECT acknowledged_at_utc_ms FROM reminder_deliveries WHERE reminder_id=? AND installation_id=?"));
            ack.addBindValue(firstId);
            ack.addBindValue(storeForAck->installationId());
            QVERIFY(ack.exec() && ack.next());
            QVERIFY(ack.value(0).isNull()); // 普通单次关闭不写持续确认
        }
        scheduler->checkDue(second.addMSecs(-1));
        QCOMPARE(triggered.count(), 1);
        QVERIFY(visibleReminders().isEmpty());
        QVERIFY(snapshot() == delivered);

        scheduler->checkDue(second);
        QCOMPARE(triggered.count(), 2);
        QCOMPARE(triggered.at(1).at(1).toString(), secondId);
        QCOMPARE(visibleReminders().size(), 1);
        popup = visibleReminders().first();
        QCOMPARE(popup->reminderId(), secondId);
        // Disconnect just the app's browser launcher, not the button signal
        // or the popup's cleanup. Never invoke xdg-open / QDesktopServices.
        QVERIFY(QObject::disconnect(popup.data(), &ReminderPopup::openRequested, &app, nullptr));
        QSignalSpy opened(popup.data(), &ReminderPopup::openRequested);
        auto *open = popup->findChild<QPushButton *>(QStringLiteral("ReminderOpenButton"));
        QVERIFY(open);
        open->click();
        QCOMPARE(opened.count(), 1);
        const auto target = opened.first().first().toString();
        QCOMPARE(target, id);
        const auto destination = server->launchUrl(target);
        QVERIFY(!destination.hasQuery());
        QVERIFY(QUrlQuery(destination.fragment()).queryItemValue("task") == id);
        QTRY_VERIFY(!popup);
        scheduler->checkDue(second.addDays(1));
        QCOMPARE(triggered.count(), 2);
        QVERIFY(visibleReminders().isEmpty());
        const auto finalTask = snapshot();
        QVERIFY(reminderAt(finalTask, second).value("delivered").toBool());
        QVERIFY(!finalTask.value("completed").toBool(true));
        QCOMPARE(finalTask.value("revision"), scheduled.value("revision"));

        // 持续提醒：到点投递一次，弹窗明确关闭写入 acknowledgedAt 后不再重复。
        const QDateTime continuousBase = second.addSecs(120);
        const auto continuousCreated = request("POST", tasks, {{"title", "持续提醒桌面"},
            {"allDayDate", "2026-12-01"}, {"continuousReminder", true},
            {"reminders", QJsonArray{double(continuousBase.toMSecsSinceEpoch())}}});
        QCOMPARE(continuousCreated.status, 201);
        const auto continuousTask = continuousCreated.body.value("task").toObject();
        const QString continuousId = continuousTask.value("id").toString();
        QVERIFY(continuousTask.value("continuousReminder").toBool());
        const QString continuousReminderId = reminderAt(continuousTask, continuousBase).value("id").toString();
        QVERIFY(isUuid(continuousReminderId));
        const int triggersBeforeContinuous = triggered.count();
        scheduler->checkDue(continuousBase);
        QCOMPARE(triggered.count(), triggersBeforeContinuous + 1);
        QCOMPARE(triggered.last().at(1).toString(), continuousReminderId);
        QTRY_COMPARE(visibleReminders().size(), 1);
        QPointer<ReminderPopup> continuousPopup = visibleReminders().first();
        QCOMPARE(continuousPopup->entityId(), continuousId);
        QCOMPARE(continuousPopup->reminderId(), continuousReminderId);
        auto *continuousDismiss = continuousPopup->findChild<QToolButton *>(QStringLiteral("ReminderDismissButton"));
        QVERIFY(continuousDismiss);
        continuousDismiss->click();
        QTRY_VERIFY(!continuousPopup);
        {
            QSqlQuery ack(Database::instance().connection());
            ack.prepare(QStringLiteral("SELECT acknowledged_at_utc_ms FROM reminder_deliveries WHERE reminder_id=? AND installation_id=?"));
            ack.addBindValue(continuousReminderId);
            ack.addBindValue(storeForAck->installationId());
            QVERIFY(ack.exec() && ack.next());
            QVERIFY(ack.value(0).isNull() == false);
        }
        scheduler->checkDue(continuousBase.addSecs(30));
        QCOMPARE(triggered.count(), triggersBeforeContinuous + 1);
        QVERIFY(visibleReminders().isEmpty());
        const auto continuousTaskAfter = snapshotById(continuousId);
        QCOMPARE(continuousTaskAfter.value("revision"), continuousTask.value("revision"));
        QVERIFY(!continuousTaskAfter.value("completed").toBool(true));

        // An old tab must not write into a restored snapshot, even if the
        // task ID and revision survived. A failed restore keeps the session.
        auto *store = app.findChild<TaskStore *>();
        QVERIFY(store);
        const auto backup = dir.filePath("snapshot.klb");
        QVERIFY(store->exportBackup(backup));
        QVERIFY(!app.importBackup(dir.filePath("missing.klb")));
        QCOMPARE(request("GET", tasks, {}).status, 200);
        QVERIFY(app.importBackup(backup));
        QCOMPARE(request("POST", tasks, {{"title", "stale"}}).status, 401);
        QCOMPARE(request("GET", tasks, {}).status, 401);
        token = QUrlQuery(server->launchUrl().fragment()).queryItemValue("token").toLatin1();
        QCOMPARE(snapshot().value("title").toString(), title);
        app.shutdown();
        QVERIFY(!Database::instance().isOpen());
    }
};

QTEST_MAIN(WebDesktopTest)
#include "tst_webdesktop.moc"
