#include "UiCompat.h"
#include "QtCompat.h"
#include <QtTest/QtTest>

#include "Common.h"
#include "app/KylinMemoApp.h"
#include "app/NoteManager.h"
#include "app/ReminderScheduler.h"
#include "app/Settings.h"
#include "app/TaskStore.h"
#include "app/TrayController.h"
#include "app/TrayIconPreference.h"
#include "db/Database.h"
#include "localweb/LocalWebServer.h"
#include "ui/Markdown.h"
#include "ui/MarkdownEditor.h"
#include "ui/NoteWidget.h"
#include "ui/NoteSchedulePopup.h"
#include "ui/ReminderPopup.h"
#include "ui/TodayWidget.h"
#include "ui/AppIcons.h"
#include "ui/design/ThemeManager.h"
#include "ui/design/TypeSystem.h"

#include <QAbstractButton>
#include <QBuffer>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QEventLoop>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSet>
#include <QSqlQuery>
#include <QSystemTrayIcon>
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

// Capture only the synthetic widgets, not the Windows desktop or other apps.
bool captureNative(QWidget *owner, const QString &name, QWidget *popup = nullptr)
{
    const QString dir = kl::envString("KYLINMEMO_SCREENSHOT_DIR");
    if (dir.isEmpty() || QApplication::platformName() != QLatin1String("windows")) return true;
    const QRect surface(owner->mapToGlobal(QPoint()), owner->size());
    const QRect floating = popup ? QRect(popup->mapToGlobal(QPoint()), popup->size()) : QRect();
    const QRect canvas = surface.united(floating).adjusted(-10, -10, 10, 10);
    const QPixmap paper = owner->grab();
    const QPixmap menu = popup ? popup->grab() : QPixmap();
    const auto composite = [&](const QString &file, const QColor &background) {
        QImage image(canvas.size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.fill(background);
        QPainter painter(&image);
        painter.scale(2, 2);
        painter.drawPixmap(surface.topLeft() - canvas.topLeft(), paper);
        if (popup) painter.drawPixmap(floating.topLeft() - canvas.topLeft(), menu);
        painter.end();
        return image.save(dir + '/' + file + QStringLiteral(".png"));
    };
    const QColor light(QStringLiteral("#E9E9E9"));
    const QColor dark(QStringLiteral("#24272E"));
    const bool darkTheme = ThemeManager::instance().resolvedTheme() == ds::Theme::Dark;
    return composite(name, darkTheme ? dark : light) &&
           composite(name + QStringLiteral("-alternate-bg"), darkTheme ? light : dark);
}

QJsonObject reminderAt(const QJsonObject &task, const QDateTime &time)
{
    for (const auto &value : task.value("reminders").toArray()) {
        const auto row = value.toObject();
        if (row.value("triggerAtUtcMs").toDouble() == double(time.toMSecsSinceEpoch())) return row;
    }
    return {};
}

QList<TodayWidget *> topLevelTodayWidgets()
{
    QList<TodayWidget *> widgets;
    for (QWidget *window : QApplication::topLevelWidgets()) {
        if (auto *widget = qobject_cast<TodayWidget *>(window)) widgets.append(widget);
    }
    return widgets;
}

QAction *trayDesktopWidgetAction(KylinMemoApp &app)
{
    auto *tray = app.findChild<TrayController *>();
    if (!tray) return nullptr;
    auto *icon = tray->findChild<QSystemTrayIcon *>();
    if (!icon || !icon->contextMenu()) return nullptr;
    for (QAction *action : icon->contextMenu()->actions()) {
        if (action->text() == QStringLiteral("桌面小组件")) return action;
    }
    return nullptr;
}

// 托盘右键菜单的真正入口：QSystemTrayIcon::setContextMenu() 挂载的菜单。
QMenu *trayContextMenu(KylinMemoApp &app)
{
    auto *tray = app.findChild<TrayController *>();
    auto *icon = tray ? tray->findChild<QSystemTrayIcon *>() : nullptr;
    return icon ? icon->contextMenu() : nullptr;
}

// 托盘菜单几何（逻辑像素），全部以 actionGeometry() 的行矩形为锚：行矩形含 QSS 的 6px 行
// 边距，紧贴卡片 1px 边线；菜单若在卡片外再加透明阴影边距，行矩形随卡片内移，相对几何不变。
namespace TrayMenuSpec {
constexpr int kCardBorder = 1;        // 卡片边线
constexpr int kRowInset = 6;          // 悬停底色、分隔线距行矩形两缘
constexpr int kIconSize = 18;         // 图标边长
constexpr int kIconFromCardLeft = 17; // 图标左缘距卡片左边（计划 16–18）
constexpr int kIconFromRowLeft = kIconFromCardLeft - kCardBorder;
constexpr int kIconTextGap = 12;      // 图标与文字间距
constexpr int kSeparatorHeight = 9;   // 分隔线 1px + 上下 4px
QRect iconRect(const QRect &row)
{
    return QRect(row.left() + kIconFromRowLeft, row.top() + (row.height() - kIconSize) / 2,
                 kIconSize, kIconSize);
}
int textLeft(const QRect &row) { return iconRect(row).right() + 1 + kIconTextGap; }
} // namespace TrayMenuSpec

// 逻辑坐标 band 内与底色明度差大于 40 的不透明像素包围盒（文字、图标）；悬停底色、分隔线
// 与底色接近，不计入；半透明像素属于卡片外阴影或抗锯齿边缘，也不计入。
// 结果按图像 DPR 换算回逻辑像素。
QRect inkBox(const QImage &image, const QRect &band, const QColor &background)
{
    const qreal dpr = image.devicePixelRatio();
    const int backgroundLightness = background.lightness();
    const int left = qMax(0, qFloor(band.left() * dpr));
    const int top = qMax(0, qFloor(band.top() * dpr));
    const int right = qMin(image.width() - 1, qFloor((band.right() + 1) * dpr) - 1);
    const int bottom = qMin(image.height() - 1, qFloor((band.bottom() + 1) * dpr) - 1);
    QRect box;
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            const QColor color = kl::pixelColor(image, x, y);
            if (color.alpha() < 255 || qAbs(color.lightness() - backgroundLightness) <= 40) continue;
            const QRect pixel(qFloor(x / dpr), qFloor(y / dpr), 1, 1);
            box = box.isNull() ? pixel : box.united(pixel);
        }
    }
    return box;
}

// 逻辑坐标 band 内精确等于 color 的像素包围盒（悬停底色块）。
QRect colorBox(const QImage &image, const QRect &band, const QColor &color)
{
    const qreal dpr = image.devicePixelRatio();
    const int left = qMax(0, qFloor(band.left() * dpr));
    const int top = qMax(0, qFloor(band.top() * dpr));
    const int right = qMin(image.width() - 1, qFloor((band.right() + 1) * dpr) - 1);
    const int bottom = qMin(image.height() - 1, qFloor((band.bottom() + 1) * dpr) - 1);
    QRect box;
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            if (kl::pixelColor(image, x, y) != color) continue;
            const QRect pixel(qFloor(x / dpr), qFloor(y / dpr), 1, 1);
            box = box.isNull() ? pixel : box.united(pixel);
        }
    }
    return box;
}

QColor pixelAt(const QImage &image, const QPoint &logical)
{
    const qreal dpr = image.devicePixelRatio();
    return kl::pixelColor(image, qRound(logical.x() * dpr), qRound(logical.y() * dpr));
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
        QVERIFY(qputenv("KYLINMEMO_DATA_DIR", dir.path().toUtf8()));
        QVERIFY(databasePath() == QDir(dir.path()).filePath("kylinmemo.db"));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir(dir.path()).filePath("settings"));
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, QDir(dir.path()).filePath("system"));
        {
            QSettings theme(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("kylinmemo"), QStringLiteral("kylinmemo"));
            theme.setValue(QStringLiteral("appearance/theme"), QStringLiteral("light"));
        }
        ThemeManager::instance().applyBootstrap(*qApp);
        qApp->setFont(ds::qfont(ds::FontScene::Base));
        Settings::instance().setUpdateBaseUrl(QString());
        qApp->setQuitOnLastWindowClosed(false);

        {
        KylinMemoApp app;
        QString error;
        QVERIFY2(app.init(&error, true, true), qPrintable(error));
        QVERIFY(Database::instance().path() == QDir(dir.path()).filePath("kylinmemo.db"));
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
#if QT_VERSION >= QT_VERSION_CHECK(5, 9, 0)
            req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
#endif
            req.setRawHeader("Authorization", "Bearer " + token);
            QBuffer bodyBuffer;
            QNetworkReply *reply;
            if (method == "GET") {
                reply = http.get(req);
            } else {
                req.setRawHeader("Origin", origin);
                req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
                const auto data = QJsonDocument(body).toJson(QJsonDocument::Compact);
                if (method == "PATCH") {
                    // Qt 5.5 only has the QIODevice* overload; keep the buffer
                    // alive until the synchronous wait below has finished.
                    bodyBuffer.setData(data);
                    bodyBuffer.open(QIODevice::ReadOnly);
                    reply = http.sendCustomRequest(req, method, &bodyBuffer);
                } else {
                    reply = method == "POST" ? http.post(req, data) : http.put(req, data);
                }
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
        QCOMPARE(preferences.value("avatarChoice").toString(), QStringLiteral("custom"));
        QCOMPARE(request("PUT", QStringLiteral("/api/v1/settings"), {{"autostart", true}}).status, 409);
        QCOMPARE(request("PUT", QStringLiteral("/api/v1/settings"), {{"autostart", 1}}).status, 400);
        for (const auto &invalidAvatar : {QJsonObject{{"avatarChoice", 1}}, QJsonObject{{"avatarChoice", "red"}},
                                          QJsonObject{{"avatarChoice", "CUSTOM"}},
                                          QJsonObject{{"avatarChoice", "white"}, {"extra", 1}}}) {
            QCOMPARE(request("PUT", QStringLiteral("/api/v1/settings"), invalidAvatar).status, 400);
            QCOMPARE(Settings::instance().avatarChoice(), QStringLiteral("custom"));
        }
        QVERIFY(!Settings::instance().setAvatarChoice(QStringLiteral("red")));
        const auto chosenAvatar = request("PUT", QStringLiteral("/api/v1/settings"), {{"avatarChoice", "white"}});
        QCOMPARE(chosenAvatar.status, 200);
        QCOMPARE(chosenAvatar.body.value("settings").toObject().value("avatarChoice").toString(), QStringLiteral("white"));
        QCOMPARE(Settings::instance().avatarChoice(), QStringLiteral("white"));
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

        note->focusEditor();
        auto *editor = note->findChild<MarkdownEditor *>();
        QVERIFY(editor);

        // The browser editor stores structured Markdown in the same body field.
        // The native note must accept it without a conversion database, then
        // flush its own Markdown edit back through the identical web snapshot.
        const QString webMarkdown = QStringLiteral("## Web 标题\n\n**Web 粗体**\n\n- [x] Web 检查项\n\n"
                                                   "<u>Web 下划线</u> <mark data-color=\"green\">Web 高亮</mark>");
        const auto webEdited = request("PATCH", taskPath,
            {{"revision", snapshot().value("revision")}, {"body", webMarkdown},
             {"tags", QJsonArray{QStringLiteral("微信采集")}}});
        QCOMPARE(webEdited.status, 200);
        QTRY_COMPARE(editor->content(), webMarkdown);
        QCOMPARE(note->snapshot().body, webMarkdown);
        QCOMPARE(snapshot().value("tags").toArray(), QJsonArray{QStringLiteral("微信采集")});
        QTRY_VERIFY(editor->preview()->toHtml().contains(QStringLiteral("Web 标题")));
        const QString formatted = Markdown::toHtml(webMarkdown);
        QVERIFY(formatted.contains(QStringLiteral("<u>Web 下划线</u>")));
        QVERIFY(formatted.contains(QStringLiteral(";\">Web 高亮</span>")));

        auto *titleEdit = note->findChild<QLineEdit *>(QStringLiteral("NoteTitleEdit"));
        auto *palette = note->findChild<QAbstractButton *>(QStringLiteral("NotePaletteButton"));
        auto *pin = note->findChild<QAbstractButton *>(QStringLiteral("NotePinButton"));
        auto *scheduleButton = note->findChild<QAbstractButton *>(QStringLiteral("NoteScheduleButton"));
        auto *more = note->findChild<QAbstractButton *>(QStringLiteral("NoteMoreButton"));
        QVERIFY(titleEdit && palette && pin && scheduleButton && more);
        QCOMPARE(titleEdit->text(), title);
        QVERIFY(scheduleButton->isVisible() && more->isVisible());

        // 新便签默认紧凑尺寸；标题不再有完成框，顶栏保留三个小图标。
        QCOMPARE(note->size(), QSize(DefaultWidth, DefaultHeight));
        QVERIFY(!note->findChild<QCheckBox *>(QStringLiteral("NoteComplete")));
        auto *closeButton = note->findChild<QAbstractButton *>(QStringLiteral("CloseButton"));
        auto *formatButton = note->findChild<QAbstractButton *>(QStringLiteral("NoteFormatButton"));
        QVERIFY(closeButton && formatButton);
        QVERIFY(!note->findChild<QAbstractButton *>(QStringLiteral("OpenTaskButton")));
        QVERIFY(palette->width() <= 24 && pin->width() <= 24 && closeButton->width() <= 24);
        QVERIFY(formatButton->isVisible() && formatButton->isEnabled());

        const auto sendNoteEvent = [&](QEvent::Type type) {
            QEvent event(type);
            QApplication::sendEvent(note.data(), &event);
        };
        sendNoteEvent(QEvent::Leave);
        QTRY_VERIFY(!palette->isVisible() && !pin->isVisible() && !closeButton->isVisible());
        const QRect contentRect = editor->geometry();
        QVERIFY(captureNative(note, QStringLiteral("desktop-note-toolbar-hidden")));
        sendNoteEvent(QEvent::Enter);
        QTRY_VERIFY(palette->isVisible() && pin->isVisible() && closeButton->isVisible());
        QCOMPARE(editor->geometry(), contentRect);
        QVERIFY(captureNative(note, QStringLiteral("desktop-note-toolbar-hover")));
        sendNoteEvent(QEvent::Leave);
        QTRY_VERIFY(!palette->isVisible() && !pin->isVisible() && !closeButton->isVisible());

        // 键盘 Tab 在顶栏隐藏时也能唤出并进入操作按钮。
        titleEdit->setFocus();
        QCoreApplication::processEvents();
        QTest::keyClick(titleEdit, Qt::Key_Tab);
        QCoreApplication::processEvents();
        QVERIFY(palette->isVisible() && pin->isVisible() && closeButton->isVisible());
        sendNoteEvent(QEvent::Leave);

        QVERIFY(captureNative(note, QStringLiteral("desktop-note-paper")));

        const auto beforeAppearance = snapshot();
        bool paletteVisible = false;
        bool paletteCaptured = false;
        bool paletteGrid = false;
        bool paletteArrowKeys = false;
        bool paletteMenuKeepsActions = false;
        QTimer::singleShot(0, note.data(), [&]() {
            if (auto *menu = note->findChild<QMenu *>(QStringLiteral("NoteColorMenu"))) {
                paletteVisible = menu->isVisible();
                QSet<int> cols, rows;
                int swatches = 0;
                for (QToolButton *swatch : menu->findChildren<QToolButton *>()) {
                    if (!swatch->property("noteColor").isValid()) continue;
                    ++swatches;
                    const QPoint center = swatch->mapTo(menu, swatch->rect().center());
                    cols.insert(center.x());
                    rows.insert(center.y());
                }
                paletteGrid = swatches == ColorCount && ColorCount == 12 &&
                              cols.size() == 6 && rows.size() == 2;
                QEvent leave(QEvent::Leave);
                QApplication::sendEvent(note.data(), &leave);
                QCoreApplication::processEvents();
                paletteMenuKeepsActions = palette->isVisible() && pin->isVisible() && closeButton->isVisible();
                paletteArrowKeys = menu->findChild<QAction *>(QStringLiteral("NoteColorPeach")) &&
                                   menu->findChild<QAction *>(QStringLiteral("NoteColorLightGray")) &&
                                   menu->findChild<QAction *>(QStringLiteral("NoteColorBlack"));
                QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
                QApplication::sendEvent(menu, &right);
                QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
                QApplication::sendEvent(menu, &down);
                auto *periwinkle = menu->findChild<QToolButton *>(QStringLiteral("NoteColorSwatchPeriwinkle"));
                paletteArrowKeys = paletteArrowKeys && periwinkle &&
                                   periwinkle->property("keyboardFocus").toBool();
                paletteCaptured = captureNative(note, QStringLiteral("desktop-note-palette"), menu);
                if (auto *peach = menu->findChild<QAction *>(QStringLiteral("NoteColorPeach"))) peach->trigger();
                menu->hide();
            }
        });
        sendNoteEvent(QEvent::Enter);
        palette->click();
        QTRY_VERIFY(paletteVisible && paletteCaptured && paletteGrid && paletteArrowKeys && paletteMenuKeepsActions);
        QTRY_COMPARE(storeForAck->desktopNote(id).color, NoteColor::Peach);
        pin->click();
        QTRY_COMPARE(storeForAck->desktopNote(id).layer, NoteLayer::OnTop);
        QVERIFY(pin->isChecked());
        QVERIFY(note->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        QVERIFY(captureNative(note, QStringLiteral("desktop-note-pinned")));
        QCOMPARE(snapshot().value("starred"), beforeAppearance.value("starred"));
        QCOMPARE(snapshot().value("revision"), beforeAppearance.value("revision"));

        // Close the native editor before its autosave fires. The next web
        // snapshot must contain the edit but no longer show a desktop note.
        const QString text = QStringLiteral("原生便签写回 **加粗**\n\n- [ ] 原生检查项");
        const QString nativeTitle = QStringLiteral("Native note title");
        titleEdit->setFocus();
        titleEdit->selectAll();
        QTest::keyClicks(titleEdit, nativeTitle);
        editor->textEditor()->setPlainText(text);
        QVERIFY(note->titleDirty() && note->descriptionDirty());
        const QString viewSettings = QStringLiteral("/api/v1/view-preferences");
        const QString listScope = QStringLiteral("list:") + initial.value("listId").toString();
        const auto view = request("PUT", viewSettings,
            {{"scope", listScope}, {"view", "board"}, {"mode", "board"}, {"order", "date"}, {"group", "section"}});
        QCOMPARE(view.status, 200);
        QVERIFY(note->titleDirty() && note->descriptionDirty());
        QCOMPARE(storeForAck->entity(id).title, title);
        const auto savedViews = request("GET", viewSettings, {}).body.value("preferences").toObject();
        const auto savedView = savedViews.value(listScope).toObject();
        QCOMPARE(savedView.value("mode").toString(), QStringLiteral("board"));
        QCOMPARE(savedView.value("views").toObject().value("board").toObject().value("order").toString(), QStringLiteral("date"));
        QCOMPARE(request("PUT", viewSettings, {{"scope", listScope}, {"view", "board"}, {"order", "invalid"}}).status, 400);
        QCOMPARE(request("GET", viewSettings, {}).body.value("preferences").toObject(), savedViews);

        // 时间线视图已删除：`view` 与 `mode` 只接受 list/board，其余一律 400 且不落盘。
        QCOMPARE(request("PUT", viewSettings, {{"scope", "all"}, {"view", "timeline"}, {"order", "date"}}).status, 400);
        QCOMPARE(request("PUT", viewSettings, {{"scope", "all"}, {"view", "list"}, {"mode", "timeline"}}).status, 400);
        QCOMPARE(request("GET", viewSettings, {}).body.value("preferences").toObject(), savedViews);

        // 旧版本留下的偏好：active mode 为 timeline，列表视图有自己的分组/排序，已删除的时间线视图也留有选项。
        const QString legacyScope = QStringLiteral("all");
        const QJsonObject listViewOptions{{QStringLiteral("order"), QStringLiteral("date")}, {QStringLiteral("group"), QStringLiteral("none")}};
        const QJsonObject timelineViewOptions{{QStringLiteral("order"), QStringLiteral("priority")}};
        const QJsonObject legacyViews{{QStringLiteral("list"), listViewOptions}, {QStringLiteral("timeline"), timelineViewOptions}};
        const QJsonObject legacy{{QStringLiteral("mode"), QStringLiteral("timeline")}, {QStringLiteral("views"), legacyViews}};
        QJsonObject seeded = Settings::instance().viewPreferences();
        seeded.insert(legacyScope, legacy);
        QVERIFY(Settings::instance().setViewPreferences(seeded));
        const auto legacyRead = request("GET", viewSettings, {}).body.value("preferences").toObject().value(legacyScope).toObject();
        QCOMPARE(legacyRead.value("mode").toString(), QStringLiteral("list"));
        QCOMPARE(legacyRead.value("views").toObject().value("list").toObject(), listViewOptions);
        QVERIFY(!legacyRead.value("views").toObject().contains(QStringLiteral("timeline")));
        // GET 只读：存储里的原始 mode 仍是 timeline，时间线选项也原样保留。
        QCOMPARE(Settings::instance().viewPreferences().value(legacyScope).toObject(), legacy);

        // 只改列表的分组/排序不会覆盖原始的旧 mode；读出来的仍是 list 加列表自己的选项。
        const auto listOptions = request("PUT", viewSettings, {{"scope", legacyScope}, {"view", "list"}, {"order", "title"}, {"group", "section"}});
        QCOMPARE(listOptions.status, 200);
        QCOMPARE(listOptions.body.value("preference").toObject().value("mode").toString(), QStringLiteral("list"));
        const QJsonObject updatedListOptions{{QStringLiteral("order"), QStringLiteral("title")}, {QStringLiteral("group"), QStringLiteral("section")}};
        const QJsonObject updatedViews{{QStringLiteral("list"), updatedListOptions}, {QStringLiteral("timeline"), timelineViewOptions}};
        const QJsonObject legacyAfter{{QStringLiteral("mode"), QStringLiteral("timeline")}, {QStringLiteral("views"), updatedViews}};
        QCOMPARE(Settings::instance().viewPreferences().value(legacyScope).toObject(), legacyAfter);
        const auto legacyReread = request("GET", viewSettings, {}).body.value("preferences").toObject().value(legacyScope).toObject();
        QCOMPARE(legacyReread.value("mode").toString(), QStringLiteral("list"));
        QCOMPARE(legacyReread.value("views").toObject().value("list").toObject(), updatedListOptions);
        QVERIFY(!legacyReread.value("views").toObject().contains(QStringLiteral("timeline")));

        // 明确切换视图时才写入新的 mode；已删除视图的原始选项不被清理。
        const auto explicitMode = request("PUT", viewSettings, {{"scope", legacyScope}, {"view", "list"}, {"mode", "board"}});
        QCOMPARE(explicitMode.status, 200);
        QCOMPARE(explicitMode.body.value("preference").toObject().value("mode").toString(), QStringLiteral("board"));
        const QJsonObject storedAfter = Settings::instance().viewPreferences().value(legacyScope).toObject();
        QCOMPARE(storedAfter.value("mode").toString(), QStringLiteral("board"));
        QCOMPARE(storedAfter.value("views").toObject().value("timeline").toObject(), timelineViewOptions);
        QVERIFY(note->titleDirty() && note->descriptionDirty());
        note->close();
        QTRY_VERIFY(!note);
        QVERIFY(notes->isEmpty());
        const auto edited = snapshot();
        QCOMPARE(edited.value("title").toString(), nativeTitle);
        QCOMPARE(edited.value("body").toString(), text);
        QVERIFY(!edited.value("desktopOpen").toBool(true));
        QVERIFY(!edited.value("deleted").toBool(true));

        // The web endpoint reopens the same projection, with its local color and layer.
        QCOMPARE(request("PUT", taskPath + "/desktop-note", {{"open", true}}).status, 200);
        note = notes->note(id);
        QVERIFY(note && note->isVisible());
        QCOMPARE(note->snapshot().color, NoteColor::Peach);
        QCOMPARE(note->layer(), NoteLayer::OnTop);
        QVERIFY(note->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        QSignalSpy openMain(notes, &NoteManager::taskOpenRequested);
        QVERIFY(QObject::disconnect(notes, &NoteManager::taskOpenRequested, &app, nullptr));
        auto *moreButton = note->findChild<QAbstractButton *>(QStringLiteral("NoteMoreButton"));
        QVERIFY(moreButton);
        bool menuCaptured = false;
        bool menuRealActions = false;
        QTimer::singleShot(0, note.data(), [&]() {
            if (auto *menu = note->findChild<QMenu *>(QStringLiteral("NoteMoreMenu"))) {
                QStringList names;
                for (QAction *action : menu->actions()) {
                    if (!action->isSeparator() && action->isVisible()) names << action->objectName();
                }
                names.sort();
                QStringList expected{QStringLiteral("NoteActionComplete"), QStringLiteral("NoteActionNew"),
                                     QStringLiteral("NoteActionOpenMain"), QStringLiteral("NoteActionTrash")};
                expected.sort();
                menuRealActions = names == expected;
                menuCaptured = captureNative(note, QStringLiteral("desktop-note-more"), menu);
                if (auto *main = menu->findChild<QAction *>(QStringLiteral("NoteActionOpenMain"))) main->trigger();
                menu->hide();
            }
        });
        moreButton->click();
        QTRY_COMPARE(openMain.count(), 1);
        QVERIFY(menuCaptured && menuRealActions && openMain.first().first().toString().isEmpty());
        QVERIFY(!QUrlQuery(server->launchUrl().fragment()).hasQueryItem(QStringLiteral("task")));

        // Exercise the actual footer entry, then reuse the popup's draft setters
        // to cover the same store/API round-trip for several kinds of schedule.
        scheduleButton = note->findChild<QAbstractButton *>(QStringLiteral("NoteScheduleButton"));
        QVERIFY(scheduleButton && scheduleButton->isEnabled());
        const auto openSchedule = [&]() -> NoteSchedulePopup * {
            scheduleButton->click();
            return note->findChild<NoteSchedulePopup *>();
        };

        // Native schedule popup regression: fixed content height, compact
        // calendar/entry spacing, short-screen internal scroll, compact time
        // page with bounded candidate list, and self-painted light Gaussian
        // shadow whose transparent margin is independent from card anchoring.
        {
            DatePickerPopup schedulePopup(nullptr, DatePickerPopup::Mode::Schedule);
            QVERIFY(schedulePopup.scheduleMode());
            schedulePopup.setScheduleSingleAllDay(QDate(2032, 2, 28));
            QScreen *screen = kl::screenAt(QPoint(140, 15));
            if (!screen) screen = QGuiApplication::primaryScreen();
            QVERIFY(screen);
            const QRect area = screen->availableGeometry();
            const QRect anchorRect(area.left() + 60, area.top(), 80, 30);
            schedulePopup.popupAt(anchorRect);
            QVERIFY(schedulePopup.isVisible());
            QCoreApplication::processEvents();

            auto *card = schedulePopup.findChild<QWidget *>(QStringLiteral("DatePickerCard"));
            QVERIFY(card);
            QCOMPARE(card->width(), 260);
            const QRect cardLocal = card->geometry();
            QVERIFY(cardLocal.left() >= 6 && cardLocal.left() <= 12);
            QCOMPARE(cardLocal.left(), cardLocal.top());
            QCOMPARE(cardLocal.right(), schedulePopup.width() - 1 - cardLocal.left());
            QCOMPARE(cardLocal.bottom(), schedulePopup.height() - 1 - cardLocal.top());
            QVERIFY(!card->graphicsEffect());
            const int maxCardHeight = area.height() - 2 * cardLocal.left() - 16;
            const int expectedCardHeight = qMin(540, qMax(0, maxCardHeight));
            if (expectedCardHeight >= 120) QCOMPARE(card->height(), expectedCardHeight);
            QVERIFY(card->height() <= 540);

            const QRect cardGlobal(card->mapToGlobal(QPoint(0, 0)), card->size());
            const int roomBelow = area.bottom() + 1 - 8 - (anchorRect.bottom() + 1 + 6);
            const int dateCardHeight = card->height();
            const bool anchoredBelow = roomBelow >= dateCardHeight;
            if (anchoredBelow) {
                QCOMPARE(cardGlobal.left(), anchorRect.left());
                QCOMPARE(cardGlobal.top(), anchorRect.bottom() + 1 + 6);
            }
            QVERIFY(cardGlobal.left() >= area.left() + 8);
            QVERIFY(cardGlobal.right() <= area.right() - 8);
            QVERIFY(cardGlobal.top() >= area.top() + 8);
            QVERIFY(cardGlobal.bottom() <= area.bottom() - 8);

            auto *mainScroll = schedulePopup.findChild<QScrollArea *>(
                QStringLiteral("NoteScheduleMainScroll"));
            QVERIFY(mainScroll);
            int dayBottom = -1;
            for (QToolButton *day : schedulePopup.findChildren<QToolButton *>(
                     QStringLiteral("DatePickerDay"))) {
                dayBottom = qMax(dayBottom,
                                 day->mapTo(&schedulePopup, QPoint(0, day->height() - 1)).y());
            }
            auto entryButton = [&](const QString &key) -> QPushButton * {
                for (QPushButton *entry : schedulePopup.findChildren<QPushButton *>(
                         QStringLiteral("DatePickerEntry"))) {
                    if (entry->isVisible() && entry->property("entry").toString() == key)
                        return entry;
                }
                return nullptr;
            };
            QPushButton *timeEntry = entryButton(QStringLiteral("time"));
            QPushButton *reminderEntry = entryButton(QStringLiteral("reminder"));
            QPushButton *recurrenceEntry = entryButton(QStringLiteral("recurrence"));
            QVERIFY2(dayBottom >= 0, "calendar day buttons are not laid out");
            QVERIFY2(timeEntry, "time entry is not visible");
            QVERIFY2(reminderEntry, "reminder entry is not visible");
            QVERIFY2(recurrenceEntry, "recurrence entry is not visible");
            const int entryTop = timeEntry->mapTo(&schedulePopup, QPoint(0, 0)).y();
            QVERIFY2(entryTop - dayBottom - 1 <= 16,
                     qPrintable(QStringLiteral("calendar-entry gap %1").arg(entryTop - dayBottom - 1)));

            // Shadow is painted into the transparent margin (not a graphics
            // effect), stays light, and fades to transparent at the far corner.
            QImage rendered(schedulePopup.size(), QImage::Format_ARGB32_Premultiplied);
            rendered.fill(Qt::transparent);
            {
                QPainter painter(&rendered);
                schedulePopup.render(&painter);
            }
            const int midY = cardLocal.top() + card->height() / 2;
            const int edgeAlpha = qAlpha(rendered.pixel(cardLocal.left() - 1, midY));
            const int cornerAlpha = qAlpha(rendered.pixel(0, 0));
            QVERIFY2(edgeAlpha > 0, "shadow missing in transparent margin");
            QVERIFY2(edgeAlpha < 128, "schedule shadow should be light");
            QVERIFY(cornerAlpha < edgeAlpha);
            if (card->height() == 540) {
                const QPoint blankPoint = mainScroll->viewport()->mapTo(
                    &schedulePopup,
                    QPoint(mainScroll->viewport()->width() / 2,
                           mainScroll->viewport()->height() - 16));
                const QColor blankColor = kl::pixelColor(rendered, blankPoint);
                QVERIFY2(blankColor.red() >= 250 && blankColor.green() >= 250
                             && blankColor.blue() >= 250,
                         qPrintable(QStringLiteral("scroll content background %1,%2,%3")
                                        .arg(blankColor.red()).arg(blankColor.green())
                                        .arg(blankColor.blue())));
            }

            if (card->height() == 540) {
                QCOMPARE(mainScroll->verticalScrollBar()->maximum(), 0);
                QPushButton *rangeButton = nullptr;
                QPushButton *dateButton = nullptr;
                for (QPushButton *button : schedulePopup.findChildren<QPushButton *>(
                         QStringLiteral("DatePickerSegment"))) {
                    const QString segment = button->property("segment").toString();
                    if (segment == QLatin1String("range")) rangeButton = button;
                    else if (segment == QLatin1String("date")) dateButton = button;
                }
                QVERIFY(rangeButton && dateButton);
                auto assertRightInsideViewport = [&](QWidget *widget, const QString &label) {
                    QVERIFY(widget && widget->isVisible());
                    const int right = widget->mapTo(mainScroll->viewport(),
                                                    QPoint(widget->width() - 1, 0)).x();
                    QVERIFY2(right < mainScroll->viewport()->width(),
                             qPrintable(QStringLiteral("%1 right %2 outside viewport %3")
                                            .arg(label).arg(right)
                                            .arg(mainScroll->viewport()->width())));
                };
                auto checkRangeFieldsInsideViewport = [&]() {
                    QVERIFY2(mainScroll->widget()->width() <= mainScroll->viewport()->width(),
                             qPrintable(QStringLiteral("scroll content width %1 exceeds viewport %2")
                                            .arg(mainScroll->widget()->width())
                                            .arg(mainScroll->viewport()->width())));
                    assertRightInsideViewport(rangeButton, QStringLiteral("range segment"));
                    assertRightInsideViewport(
                        schedulePopup.findChild<QWidget *>(QStringLiteral("DatePickerSegmentHost")),
                        QStringLiteral("segment host"));
                    assertRightInsideViewport(
                        schedulePopup.findChild<QPushButton *>(QStringLiteral("NoteScheduleStartDate")),
                        QStringLiteral("range start date"));
                    assertRightInsideViewport(
                        schedulePopup.findChild<QPushButton *>(QStringLiteral("NoteScheduleEndDate")),
                        QStringLiteral("range end date"));
                    assertRightInsideViewport(
                        schedulePopup.findChild<QLineEdit *>(QStringLiteral("NoteScheduleStartTime")),
                        QStringLiteral("range start time"));
                    assertRightInsideViewport(
                        schedulePopup.findChild<QLineEdit *>(QStringLiteral("NoteScheduleEndTime")),
                        QStringLiteral("range end time"));
                };
                rangeButton->click();
                QTest::qWait(10);
                QCOMPARE(mainScroll->verticalScrollBar()->maximum(), 0);
                QVERIFY(!mainScroll->verticalScrollBar()->isVisible());
                checkRangeFieldsInsideViewport();
                // The main page can be forced into its short-screen scrolling
                // state while the range form is open: the viewport narrows by
                // the scrollbar width and every range field must still fit.
                schedulePopup.resize(schedulePopup.width(), 340);
                QCoreApplication::processEvents();
                QVERIFY(mainScroll->verticalScrollBar()->isVisible());
                QVERIFY(mainScroll->verticalScrollBar()->maximum() > 0);
                checkRangeFieldsInsideViewport();
                schedulePopup.resize(schedulePopup.width(), 540 + 2 * cardLocal.left());
                QCoreApplication::processEvents();
                dateButton->click();
                QCoreApplication::processEvents();
                schedulePopup.resize(schedulePopup.width(), 340);
                QCoreApplication::processEvents();
                QCOMPARE(card->height(), 340 - 2 * cardLocal.left());
                auto *vertical = mainScroll->verticalScrollBar();
                QVERIFY(vertical->maximum() > 0);
                QVERIFY2(mainScroll->widget()->width() <= mainScroll->viewport()->width(),
                         qPrintable(QStringLiteral("short scroll content width %1 exceeds viewport %2")
                                        .arg(mainScroll->widget()->width())
                                        .arg(mainScroll->viewport()->width())));
                QVERIFY(timeEntry->mapTo(mainScroll->viewport(),
                                        QPoint(timeEntry->width() - 1, 0)).x()
                        < mainScroll->viewport()->width());
                auto *mainPage = schedulePopup.findChild<QWidget *>(
                    QStringLiteral("DatePickerMainPage"));
                auto *confirm = mainPage
                    ? mainPage->findChild<QPushButton *>(QStringLiteral("DatePickerConfirm"))
                    : nullptr;
                QVERIFY(confirm && confirm->isVisible());
                const QRect shrunkCard = card->geometry();
                QVERIFY(confirm->mapTo(&schedulePopup, QPoint(0, confirm->height())).y()
                        <= shrunkCard.top() + shrunkCard.height());
                vertical->setValue(vertical->maximum());
                QCoreApplication::processEvents();
                const QRect entryInViewport(
                    timeEntry->mapTo(mainScroll->viewport(), QPoint(0, 0)), timeEntry->size());
                QVERIFY(mainScroll->viewport()->rect().intersects(entryInViewport));
                QVERIFY(captureNative(note, QStringLiteral("desktop-note-schedule-short"),
                                      &schedulePopup));
                schedulePopup.resize(schedulePopup.width(), 540 + 2 * cardLocal.left());
                QCoreApplication::processEvents();
                QCOMPARE(card->height(), 540);
            }

            timeEntry->click();
            QTest::qWait(10);
            QCoreApplication::processEvents();
            auto *timePage = schedulePopup.findChild<QWidget *>(
                QStringLiteral("DatePickerTimePage"));
            QVERIFY(timePage && timePage->isVisible());
            const int timeCardHeight = card->height();
            if (dateCardHeight == 540) {
                QVERIFY2(timeCardHeight >= 320 && timeCardHeight <= 350,
                         qPrintable(QStringLiteral("time card height %1").arg(timeCardHeight)));
                QVERIFY(timeCardHeight <= dateCardHeight - 150);
            } else {
                QVERIFY(timeCardHeight <= dateCardHeight);
            }
            if (anchoredBelow) {
                const QRect timeCardGlobal(card->mapToGlobal(QPoint(0, 0)), card->size());
                QCOMPARE(timeCardGlobal.top(), anchorRect.bottom() + 1 + 6);
                QCOMPARE(timeCardGlobal.left(), anchorRect.left());
            }
            auto *timeInput = timePage->findChild<QLineEdit *>(
                QStringLiteral("DatePickerInput"));
            QVERIFY(timeInput && timeInput->isVisible());
            QVERIFY2(timeInput->height() <= 30,
                     qPrintable(QStringLiteral("time input height %1").arg(timeInput->height())));
            auto *candidates = timePage->findChild<QListWidget *>(
                QStringLiteral("DatePickerList"));
            QVERIFY(candidates && candidates->isVisible());
            QVERIFY(candidates->maximumHeight() > 0 && candidates->maximumHeight() <= 240);
            QVERIFY(candidates->height() <= candidates->maximumHeight());
            QCOMPARE(candidates->count(), 48);
            QVERIFY(candidates->verticalScrollBar()->maximum() > 0);
            QVERIFY(timeInput->mapTo(timePage, QPoint(0, timeInput->height())).y()
                    <= candidates->mapTo(timePage, QPoint(0, 0)).y());
            auto *noTime = timePage->findChild<QPushButton *>(
                QStringLiteral("DatePickerNoTime"));
            QVERIFY(noTime && noTime->isVisible());
            QVERIFY(noTime->height() <= 30);
            QVERIFY(captureNative(note, QStringLiteral("desktop-note-schedule-time"),
                                  &schedulePopup));

            auto *timeBack = timePage->findChild<QToolButton *>(
                QStringLiteral("DatePickerNav"));
            QVERIFY(timeBack);
            timeBack->click();
            QTest::qWait(10);
            QCoreApplication::processEvents();
            QCOMPARE(card->height(), dateCardHeight);
            auto *mainPage = schedulePopup.findChild<QWidget *>(
                QStringLiteral("DatePickerMainPage"));
            QVERIFY(mainPage && mainPage->isVisible());
            if (anchoredBelow) {
                const QRect restoredGlobal(card->mapToGlobal(QPoint(0, 0)), card->size());
                QCOMPARE(restoredGlobal.top(), anchorRect.bottom() + 1 + 6);
            }

            const auto checkSubPageHeight = [&](QPushButton *entry, const QString &pageName) {
                QVERIFY(entry);
                entry->click();
                QTest::qWait(10);
                QCoreApplication::processEvents();
                QWidget *page = schedulePopup.findChild<QWidget *>(pageName);
                QVERIFY(page && page->isVisible());
                QVERIFY2(card->height() <= dateCardHeight,
                         qPrintable(QStringLiteral("%1 card height %2")
                                        .arg(pageName).arg(card->height())));
                QVERIFY2(card->height() >= 200,
                         qPrintable(QStringLiteral("%1 card height %2")
                                        .arg(pageName).arg(card->height())));
                if (anchoredBelow) {
                    const QRect pageCardGlobal(card->mapToGlobal(QPoint(0, 0)), card->size());
                    QCOMPARE(pageCardGlobal.top(), anchorRect.bottom() + 1 + 6);
                }
                auto *back = page->findChild<QToolButton *>(QStringLiteral("DatePickerNav"));
                QVERIFY(back);
                back->click();
                QTest::qWait(10);
                QCoreApplication::processEvents();
                QCOMPARE(card->height(), dateCardHeight);
            };
            checkSubPageHeight(reminderEntry, QStringLiteral("DatePickerReminderPage"));
            checkSubPageHeight(recurrenceEntry, QStringLiteral("DatePickerRecurrencePage"));

            schedulePopup.reject();
            QCoreApplication::processEvents();
        }

        QPointer<NoteSchedulePopup> calendar = openSchedule();
        QVERIFY(calendar && calendar->isValid() && calendar->isVisible());
        QVERIFY(captureNative(note, QStringLiteral("desktop-note-date"), calendar));
        const QDate from(2032, 2, 28);
        const QDate to(2032, 3, 1);
        const QDateTime midnight = fromAppTime(QDateTime(from, QTime(0, 0)));
        const QDateTime end = fromAppTime(QDateTime(to, QTime(9, 0)));
        const auto beforeCancel = snapshot();
        calendar->setScheduleAllDayRange(from, to);
        QTest::keyClick(calendar, Qt::Key_Escape);
        QTRY_VERIFY(!calendar);
        QCOMPARE(snapshot(), beforeCancel);

        calendar = openSchedule();
        QVERIFY(calendar);
        calendar->setScheduleAllDayRange(from, to);
        calendar->accept();
        QTRY_VERIFY(!calendar);
        QCOMPARE(snapshot().value("allDayDate").toString(), from.toString(Qt::ISODate));
        QCOMPARE(snapshot().value("allDayEndDate").toString(), to.toString(Qt::ISODate));
        QVERIFY(snapshot().value("startAtUtcMs").isNull());

        calendar = openSchedule();
        QVERIFY(calendar);
        const auto beforeInvalid = snapshot();
        calendar->setScheduleTimedRange(end, midnight);
        QSignalSpy invalid(calendar.data(), &NoteSchedulePopup::saveFailed);
        calendar->accept();
        QCOMPARE(invalid.count(), 1);
        QVERIFY(calendar->isVisible());
        QCOMPARE(snapshot(), beforeInvalid);
        calendar->setScheduleTimedRange(midnight, end);
        calendar->setScheduleReminderOffsets({0, 60});
        calendar->setRecurrence(QStringLiteral("weekly"));
        calendar->setPersistentReminder(true);
        auto *start = calendar->findChild<QLineEdit *>(QStringLiteral("NoteScheduleStartTime"));
        QVERIFY(start && start->isEnabled() && start->text() == QLatin1String("00:00"));
        QTest::qWait(20);
        QVERIFY(captureNative(note, QStringLiteral("desktop-note-range"), calendar));
        calendar->accept();
        QTRY_VERIFY(!calendar);
        const auto timed = snapshot();
        QTRY_VERIFY(scheduleButton->toolTip().contains(QStringLiteral("提醒")));
        QVERIFY(scheduleButton->accessibleName().contains(QStringLiteral("提醒")));
        QVERIFY(!scheduleButton->text().contains(QStringLiteral("提醒")));
        QCOMPARE(timed.value("startAtUtcMs").toDouble(), double(midnight.toMSecsSinceEpoch()));
        QCOMPARE(timed.value("dueAtUtcMs").toDouble(), double(end.toMSecsSinceEpoch()));
        QVERIFY(timed.value("allDayDate").isNull());
        QVERIFY(timed.value("continuousReminder").toBool());
        QCOMPARE(timed.value("recurrence").toString(), QStringLiteral("weekly"));
        QCOMPARE(timed.value("reminders").toArray().size(), 2);
        const auto atEndId = reminderAt(timed, end).value("id").toString();
        QVERIFY(isUuid(atEndId));
        QVERIFY(storeForAck->markReminderDelivered(atEndId, end, end));

        calendar = openSchedule();
        QVERIFY(calendar);
        calendar->setRecurrence(QStringLiteral("daily"));
        calendar->accept();
        QTRY_VERIFY(!calendar);
        const auto kept = reminderAt(snapshot(), end);
        QCOMPARE(kept.value("id").toString(), atEndId);
        QVERIFY(kept.value("delivered").toBool());
        QCOMPARE(reminderAt(snapshot(), end.addSecs(-3600)).value("id"), reminderAt(timed, end.addSecs(-3600)).value("id"));

        calendar = openSchedule();
        QVERIFY(calendar);
        calendar->setScheduleSingleAllDay(from);
        QCOMPARE(request("PATCH", taskPath, {{"revision", snapshot().value("revision")}, {"priority", 2}}).status, 200);
        const auto afterWebEdit = snapshot();
        QSignalSpy stale(calendar.data(), &NoteSchedulePopup::saveFailed);
        calendar->accept();
        QCOMPARE(stale.count(), 1);
        QCOMPARE(snapshot(), afterWebEdit);
        calendar->reject();
        QTRY_VERIFY(!calendar);

        calendar = openSchedule();
        QVERIFY(calendar);
        QAbstractButton *clear = nullptr;
        for (auto *button : calendar->findChildren<QAbstractButton *>(QStringLiteral("DatePickerClear"))) {
            if (button->isVisible() && button->text() == QStringLiteral("清除")) clear = button;
        }
        QVERIFY(clear);
        clear->click();
        if (calendar) QVERIFY2(calendar->scheduleMessage().isEmpty(), qPrintable(calendar->scheduleMessage()));
        QTRY_VERIFY(!calendar);
        const auto cleared = snapshot();
        QVERIFY(cleared.value("allDayDate").isNull() && cleared.value("startAtUtcMs").isNull() && cleared.value("dueAtUtcMs").isNull());
        QVERIFY(cleared.value("reminders").toArray().isEmpty());
        QVERIFY(!cleared.value("continuousReminder").toBool());
        QCOMPARE(cleared.value("recurrence").toString(), QStringLiteral("none"));
        note->close();
        QTRY_VERIFY(!note);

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
        {
            Entity sample = storeForAck->entity(id);
            sample.title = QStringLiteral("<计划> 长中文标题与 English 混排，检查通知里的文字层级和省略效果。 ").repeated(3);
            ReminderPopup typography(sample, firstId);
            typography.show();
            auto *heading = typography.findChild<QPushButton *>(QStringLiteral("ReminderOpenButton"));
            auto *date = typography.findChild<QLabel *>(QStringLiteral("ReminderSchedule"));
            auto *done = typography.findChild<QPushButton *>(QStringLiteral("ReminderDoneButton"));
            auto *snooze = typography.findChild<QToolButton *>(QStringLiteral("ReminderSnoozeButton"));
            QVERIFY(heading && date && done && snooze);
            QCOMPARE(heading->font().weight(), int(QFont::DemiBold));
            QCOMPARE(heading->font().pointSizeF(), ds::qfont(ds::FontScene::Section).pointSizeF());
            QCOMPARE(date->font().pointSizeF(), ds::qfont(ds::FontScene::MenuCaption).pointSizeF());
            QCOMPARE(date->textFormat(), Qt::PlainText);
            QCOMPARE(done->font().weight(), int(QFont::Normal));
            QCOMPARE(snooze->font().weight(), int(QFont::Normal));
            QCOMPARE(done->font().pointSizeF(), ds::qfont(ds::FontScene::Body).pointSizeF());
            QCOMPARE(snooze->font().pointSizeF(), done->font().pointSizeF());
            QTRY_VERIFY(heading->text().endsWith(QChar(0x2026)));
            QCOMPARE(heading->property("fullText").toString(), sample.title);
            QVERIFY(heading->toolTip().contains(sample.title));
            QVERIFY(heading->height() >= heading->fontMetrics().height());
            QVERIFY(captureNative(&typography, QStringLiteral("reminder-type-light")));
            ThemeManager::instance().setPreference(ThemeManager::Preference::Dark);
            QVERIFY(captureNative(&typography, QStringLiteral("reminder-type-dark")));
            QCOMPARE(heading->font().weight(), int(QFont::DemiBold));
            ThemeManager::instance().setPreference(ThemeManager::Preference::Light);
            typography.hide();
        }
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
        const auto backup = QDir(dir.path()).filePath("snapshot.klb");
        QVERIFY(store->exportBackup(backup));
        QVERIFY(!app.importBackup(QDir(dir.path()).filePath("missing.klb")));
        QCOMPARE(request("GET", tasks, {}).status, 200);
        QVERIFY(app.importBackup(backup));
        QCOMPARE(request("POST", tasks, {{"title", "stale"}}).status, 401);
        QCOMPARE(request("GET", tasks, {}).status, 401);
        token = QUrlQuery(server->launchUrl().fragment()).queryItemValue("token").toLatin1();
        QCOMPARE(snapshot().value("title").toString(), nativeTitle);

        // 托盘右键菜单：保留 setContextMenu 入口、原动作与分组；专用几何（统一行高、图标列、
        // 文字起点、悬停底色、分隔线）与自绘图标。断言以 actionGeometry 的行矩形为锚。
        {
            QMenu *menu = trayContextMenu(app);
            QVERIFY(menu);
            QCOMPARE(menu->objectName(), QStringLiteral("TrayMenu"));
            QVERIFY(menu->property("trayMenu").toBool());
            QList<QAction *> items;
            QList<QAction *> separators;
            QStringList texts;
            for (QAction *action : menu->actions()) {
                if (action->isSeparator()) {
                    separators.append(action);
                    continue;
                }
                texts << action->text();
                items.append(action);
            }
            const QStringList expectedTexts = QStringList{
                QStringLiteral("打开待办面板"), QStringLiteral("新建任务"), QStringLiteral("新建桌面便签"),
                QStringLiteral("显示桌面便签"), QStringLiteral("隐藏桌面便签"), QStringLiteral("桌面小组件"),
                QStringLiteral("使用统计…"), QStringLiteral("导出备份…"), QStringLiteral("覆盖恢复…"),
                QStringLiteral("检查更新…"), QStringLiteral("托盘图标"), QStringLiteral("退出")};
            QCOMPARE(texts, expectedTexts);
            QCOMPARE(separators.size(), 3);
            // 每个命令都有可解析的内置图标；原生 QAction 图标留空，图标由菜单自绘到固定图标列。
            for (QAction *action : items) {
                const QString iconName = action->property("trayIcon").toString();
                QVERIFY2(!iconName.isEmpty() && AppIcons::hasIcon(iconName), qPrintable(action->text()));
                QVERIFY(action->icon().isNull());
            }
            QAction *showNotes = items.at(3);
            QAction *hideNotes = items.at(4);
            auto openMenu = [&]() {
                menu->popup(QPoint(80, 80));
                QTRY_VERIFY(menu->isVisible());
            };
            auto closeMenu = [&]() {
                menu->setActiveAction(nullptr);
                menu->close();
                QTRY_VERIFY(!menu->isVisible());
            };
            openMenu();

            // 统一行高与列：所有命令行等高、同宽；分隔线 1px + 上下 4px，与行同宽。
            const QRect firstRow = menu->actionGeometry(items.first());
            QVERIFY(!firstRow.isEmpty());
            QSet<int> heights;
            for (QAction *action : items) {
                const QRect row = menu->actionGeometry(action);
                heights.insert(row.height());
                QCOMPARE(row.left(), firstRow.left());
                QCOMPARE(row.right(), firstRow.right());
            }
            QCOMPARE(heights.size(), 1);
            QVERIFY2(*heights.begin() >= 32, qPrintable(QStringLiteral("row height %1").arg(*heights.begin())));
            for (QAction *action : separators) {
                const QRect band = menu->actionGeometry(action);
                QCOMPARE(band.height(), TrayMenuSpec::kSeparatorHeight);
                QCOMPARE(band.left(), firstRow.left());
                QCOMPARE(band.right(), firstRow.right());
            }

            // 当前主题下的布局：图标 18px 位于固定图标列（距卡片左边 17px），图标左侧与
            // 图文之间（12px）无墨迹，文字起点统一；分隔线通贯行宽、行边距内无线。
            const ThemeManager &theme = ThemeManager::instance();
            const auto checkLayout = [&](const QImage &image, const char *label) {
                const QColor menuBg = theme.color(ds::ColorToken::MenuBg);
                const QColor divider = theme.color(ds::ColorToken::Divider);
                for (QAction *action : items) {
                    const QRect row = menu->actionGeometry(action);
                    const QRect icon = TrayMenuSpec::iconRect(row);
                    const QRect iconInk = inkBox(image, QRect(row.left(), row.top(),
                                                              icon.right() + 1 - row.left(), row.height()), menuBg);
                    QVERIFY2(!iconInk.isNull(), qPrintable(QStringLiteral("%1: icon missing on %2")
                                .arg(label, action->text())));
                    QVERIFY2(icon.contains(iconInk), qPrintable(QStringLiteral("%1: icon ink %2,%3 %4x%5 outside %6,%7 %8x%9")
                                .arg(label).arg(iconInk.x()).arg(iconInk.y()).arg(iconInk.width()).arg(iconInk.height())
                                .arg(icon.x()).arg(icon.y()).arg(icon.width()).arg(icon.height())));
                    // 图标框之前（含卡片左缘）保持空白，图标不再贴边。
                    QVERIFY(inkBox(image, QRect(row.left(), row.top(), icon.left() - row.left(), row.height()),
                                   menuBg).isNull());
                    const QRect gap(icon.right() + 1, row.top(), TrayMenuSpec::kIconTextGap, row.height());
                    QVERIFY2(inkBox(image, gap, menuBg).isNull(),
                             qPrintable(QStringLiteral("%1: icon-text gap has ink on %2").arg(label, action->text())));
                    const QRect textBand(gap.right() + 1, row.top(), row.right() - gap.right(), row.height());
                    const QRect textInk = inkBox(image, textBand, menuBg);
                    QVERIFY2(!textInk.isNull(), qPrintable(QStringLiteral("%1: text missing on %2").arg(label, action->text())));
                    // 文字起点统一，仅允许字形左侧 bearing 的 1–3px。
                    QVERIFY2(textInk.left() - TrayMenuSpec::textLeft(row) <= 3,
                             qPrintable(QStringLiteral("%1: text starts at %2, expected %3 (%4)")
                                        .arg(label).arg(textInk.left()).arg(TrayMenuSpec::textLeft(row))
                                        .arg(action->text())));
                }
                for (QAction *action : separators) {
                    const QRect band = menu->actionGeometry(action);
                    const int y = band.center().y();
                    QCOMPARE(pixelAt(image, QPoint(firstRow.left() + TrayMenuSpec::kRowInset, y)), divider);
                    QCOMPARE(pixelAt(image, QPoint(firstRow.right() - TrayMenuSpec::kRowInset, y)), divider);
                    QCOMPARE(pixelAt(image, QPoint(firstRow.left() + 2, y)), menuBg);
                    QCOMPARE(pixelAt(image, QPoint(firstRow.left() + TrayMenuSpec::kRowInset, y - 1)), menuBg);
                }
            };
            const QImage lightImage = menu->grab().toImage();
            checkLayout(lightImage, "light");

            // 悬停底色：整行通栏内缩 6px，与分隔线同宽；悬停行仍有图标。扫描范围限制在行矩形内，
            // 卡片边线的抗锯齿混色（浅色下恰好等于 MenuHover）不计入。
            const QRect hoverRow = menu->actionGeometry(items.at(1));
            auto hoverPill = [&](const QImage &image) {
                return colorBox(image, hoverRow, theme.color(ds::ColorToken::MenuHover));
            };
            menu->setActiveAction(items.at(1));
            QCoreApplication::processEvents();
            const QImage hoverImage = menu->grab().toImage();
            const QRect hoverInk = hoverPill(hoverImage);
            const QRect expectedPill(hoverRow.left() + TrayMenuSpec::kRowInset, hoverRow.top(),
                                     hoverRow.width() - 2 * TrayMenuSpec::kRowInset, hoverRow.height());
            QCOMPARE(hoverInk.left(), expectedPill.left());
            QCOMPARE(hoverInk.top(), expectedPill.top());
            QCOMPARE(hoverInk.bottom(), expectedPill.bottom());
            QVERIFY2(qAbs(hoverInk.right() - expectedPill.right()) <= 1,
                     qPrintable(QStringLiteral("hover pill right %1, expected %2 (%3)")
                                .arg(hoverInk.right()).arg(expectedPill.right())
                                .arg(hoverInk.width())));
            // 文字在行左半部分，取样点放在药丸右端内部。
            QCOMPARE(pixelAt(hoverImage, QPoint(expectedPill.right() - 2, expectedPill.center().y())),
                     theme.color(ds::ColorToken::MenuHover));
            QVERIFY(pixelAt(hoverImage, QPoint(expectedPill.left() - 1, expectedPill.center().y()))
                    != theme.color(ds::ColorToken::MenuHover));
            QVERIFY(!inkBox(hoverImage, TrayMenuSpec::iconRect(hoverRow),
                            theme.color(ds::ColorToken::MenuHover)).isNull());
            menu->setActiveAction(nullptr);
            QCoreApplication::processEvents();

            // 键盘：方向键跳过分隔线逐行移动，回车触发；鼠标：点击行矩形中心触发。
            menu->setActiveAction(nullptr);
            for (int i = 0; i < 4; ++i) QTest::keyClick(menu, Qt::Key_Down);
            QCOMPARE(menu->activeAction(), showNotes);
            QSignalSpy shown(showNotes, &QAction::triggered);
            QTest::keyClick(menu, Qt::Key_Return);
            QTRY_COMPARE(shown.count(), 1);
            QTRY_VERIFY(!menu->isVisible());
            openMenu();
            QSignalSpy hidden(hideNotes, &QAction::triggered);
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(hideNotes).center());
            QTRY_COMPARE(hidden.count(), 1);
            QTRY_VERIFY(!menu->isVisible());

            // 暗色主题：同一几何，图标/文字随主题令牌重绘，分隔线与悬停底色换色。
            openMenu();
            ThemeManager::instance().setPreference(ThemeManager::Preference::Dark);
            QCoreApplication::processEvents();
            if (!menu->isVisible()) openMenu();
            const QImage darkImage = menu->grab().toImage();
            checkLayout(darkImage, "dark");
            menu->setActiveAction(items.at(1));
            QCoreApplication::processEvents();
            const QRect darkHover = hoverPill(menu->grab().toImage());
            QCOMPARE(darkHover.left(), hoverRow.left() + TrayMenuSpec::kRowInset);
            QCOMPARE(darkHover.top(), hoverRow.top());
            QVERIFY(qAbs(darkHover.right() - (hoverRow.right() - TrayMenuSpec::kRowInset)) <= 1);
            QCOMPARE(darkHover.height(), hoverRow.height());
            ThemeManager::instance().setPreference(ThemeManager::Preference::Light);
            closeMenu();

            // HiDPI：按 2x 设备像素比渲染，几何仍按逻辑像素对齐，图标随 painter 放大而非拉伸位图。
            openMenu();
            QImage hires(menu->size() * 2, QImage::Format_ARGB32_Premultiplied);
            hires.setDevicePixelRatio(2.0);
            hires.fill(Qt::transparent);
            {
                QPainter painter(&hires);
                menu->render(&painter);
            }
            QCOMPARE(hires.devicePixelRatio(), 2.0);
            checkLayout(hires, "hidpi");
            closeMenu();
        }

        // 原生托盘黑白单色图标子菜单：立即 setIcon、持久化稳定 ID、键盘可达，
        // 且窗口图标 TrayController::trayIcon() 与白标优先级不受影响。
        {
            QMenu *menu = trayContextMenu(app);
            QVERIFY(menu);
            auto *trayObj = app.findChild<TrayController *>();
            auto *icon = trayObj ? trayObj->findChild<QSystemTrayIcon *>() : nullptr;
            QVERIFY(icon);
            auto *trayIconMenu = menu->findChild<QMenu *>(QStringLiteral("TrayIconMenu"));
            QVERIFY(trayIconMenu);
            auto *defAction = trayIconMenu->findChild<QAction *>(QStringLiteral("TrayIconDefault"));
            auto *blackAction = trayIconMenu->findChild<QAction *>(QStringLiteral("TrayIconBlack"));
            auto *whiteAction = trayIconMenu->findChild<QAction *>(QStringLiteral("TrayIconWhite"));
            QVERIFY(defAction && blackAction && whiteAction);
            QVERIFY(defAction->isCheckable() && blackAction->isCheckable() && whiteAction->isCheckable());
            QCOMPARE(TrayIconPreference::variant(), TrayIconPreference::Variant::Default);
            QVERIFY(defAction->isChecked());

            const QIcon windowIconBefore = TrayController::trayIcon();
            const qint64 windowKeyBefore = windowIconBefore.cacheKey();

            blackAction->trigger();
            QCOMPARE(TrayIconPreference::variant(), TrayIconPreference::Variant::Black);
            QVERIFY(blackAction->isChecked() && !whiteAction->isChecked() && !defAction->isChecked());
            QVERIFY(!icon->icon().isNull());
            const qint64 blackKey = icon->icon().cacheKey();
            QCOMPARE(blackKey,
                     TrayIconPreference::iconForVariant(TrayIconPreference::Variant::Black).cacheKey());
            QCOMPARE(TrayController::trayIcon().cacheKey(), windowKeyBefore);
            QVERIFY(blackKey != windowKeyBefore);

            whiteAction->trigger();
            QCOMPARE(TrayIconPreference::variant(), TrayIconPreference::Variant::White);
            QVERIFY(whiteAction->isChecked() && !blackAction->isChecked());
            const qint64 whiteKey = icon->icon().cacheKey();
            QCOMPARE(whiteKey,
                     TrayIconPreference::iconForVariant(TrayIconPreference::Variant::White).cacheKey());
            QVERIFY(whiteKey != blackKey);
            QVERIFY(whiteKey != windowKeyBefore);

            defAction->trigger();
            QCOMPARE(TrayIconPreference::variant(), TrayIconPreference::Variant::Default);
            QCOMPARE(icon->icon().cacheKey(), windowKeyBefore);

            // 键盘：方向键从默认项移到黑色项，回车触发即改托盘图标。
            trayIconMenu->popup(QPoint(80, 80));
            QTRY_VERIFY(trayIconMenu->isVisible());
            trayIconMenu->setActiveAction(defAction);
            QTest::keyClick(trayIconMenu, Qt::Key_Down);
            QCOMPARE(trayIconMenu->activeAction(), blackAction);
            QTest::keyClick(trayIconMenu, Qt::Key_Return);
            QCOMPARE(TrayIconPreference::variant(), TrayIconPreference::Variant::Black);
            QCOMPARE(icon->icon().cacheKey(), blackKey);
            trayIconMenu->close();
            defAction->trigger();
            QCOMPARE(TrayIconPreference::variant(), TrayIconPreference::Variant::Default);
            QCOMPARE(icon->icon().cacheKey(), windowKeyBefore);
        }

        // 托盘入口改名为「桌面小组件」，重复打开复用单例并记住最近展示状态。
        QAction *widgetEntry = trayDesktopWidgetAction(app);
        QVERIFY(widgetEntry);
        widgetEntry->trigger();
        QTRY_COMPARE(topLevelTodayWidgets().size(), 1);
        TodayWidget *widget = topLevelTodayWidgets().first();
        QVERIFY(widget && widget->isVisible());
        QCOMPARE(widget->scopeKey(), QStringLiteral("today"));
        QVERIFY(!widget->showCompleted());
        QVERIFY(Settings::instance().desktopWidgetOpen());
        widgetEntry->trigger();
        QCOMPARE(topLevelTodayWidgets().size(), 1);
        QCOMPARE(topLevelTodayWidgets().first(), widget);

        QScreen *screen = QGuiApplication::primaryScreen();
        QVERIFY(screen);
        const QRect available = screen->availableGeometry();
        const int widgetWidth = qBound(qMin(widget->minimumSize().width(), available.width()),
                                       420, available.width());
        const int widgetHeight = qBound(qMin(widget->minimumSize().height(), available.height()),
                                        460, available.height());
        const QRect firstGeometry(
            available.x() + qMin(30, available.width() - widgetWidth),
            available.y() + qMin(30, available.height() - widgetHeight),
            widgetWidth, widgetHeight);
        const QRect secondGeometry(
            available.x() + qMin(45, available.width() - widgetWidth),
            available.y() + qMin(40, available.height() - widgetHeight),
            widgetWidth, widgetHeight);
        widget->restorePresentation(QStringLiteral("tomorrow"), firstGeometry, true);
        QCOMPARE(widget->scopeKey(), QStringLiteral("tomorrow"));
        QVERIFY(widget->showCompleted());
        // 几何变动触发 presentationChanged，经 App 侧防抖落盘（含范围与完成显示）。
        widget->setGeometry(secondGeometry);
        QTRY_COMPARE(Settings::instance().desktopWidgetScope(), QStringLiteral("tomorrow"));
        QVERIFY(Settings::instance().desktopWidgetShowCompleted());
        QTRY_COMPARE(Settings::instance().desktopWidgetGeometry(), secondGeometry);

        // 覆盖恢复任务库时桌面小组件保持打开，设备展示状态不被数据恢复覆盖。
        QVERIFY(app.importBackup(backup));
        QVERIFY(widget->isVisible());
        QCOMPARE(widget->scopeKey(), QStringLiteral("tomorrow"));
        QVERIFY(widget->showCompleted());

        app.shutdown();
        QVERIFY(!Database::instance().isOpen());
        }
        // 正常退出保留打开状态：换用新 App 实例从同一隔离设置恢复展示。
        QVERIFY(Settings::instance().desktopWidgetOpen());
        QCOMPARE(Settings::instance().desktopWidgetScope(), QStringLiteral("tomorrow"));
        QVERIFY(Settings::instance().desktopWidgetShowCompleted());
        QScreen *restoreScreen = QGuiApplication::primaryScreen();
        QVERIFY(restoreScreen);
        const QRect restoreAvailable = restoreScreen->availableGeometry();
        const QRect offscreenGeometry(
            restoreAvailable.x() + restoreAvailable.width() + 3000,
            restoreAvailable.y() + restoreAvailable.height() + 3000,
            qMin(420, restoreAvailable.width()), qMin(460, restoreAvailable.height()));
        Settings::instance().setDesktopWidgetScope(QStringLiteral("all"));
        Settings::instance().setDesktopWidgetShowCompleted(true);
        Settings::instance().setDesktopWidgetGeometry(offscreenGeometry);
        Settings::instance().setDesktopWidgetOpen(true);
        Settings::instance().sync();

        QWidget focusSentinel;
        focusSentinel.setWindowTitle(QStringLiteral("focus sentinel"));
        focusSentinel.resize(120, 80);
        focusSentinel.show();
        focusSentinel.raise();
        focusSentinel.activateWindow();
        QCoreApplication::processEvents();
        {
            KylinMemoApp app;
            QString error;
            QVERIFY2(app.init(&error, true, true), qPrintable(error));
            QCOMPARE(topLevelTodayWidgets().size(), 1);
            TodayWidget *widget = topLevelTodayWidgets().first();
            QVERIFY(widget && widget->isVisible());
            QCOMPARE(widget->scopeKey(), QStringLiteral("all"));
            QVERIFY(widget->showCompleted());
            const QRect restored = widget->geometry();
            QVERIFY2(restoreAvailable.contains(restored),
                     qPrintable(QStringLiteral("restored %1,%2 %3x%4 outside %5,%6 %7x%8")
                                    .arg(restored.x()).arg(restored.y())
                                    .arg(restored.width()).arg(restored.height())
                                    .arg(restoreAvailable.x()).arg(restoreAvailable.y())
                                    .arg(restoreAvailable.width()).arg(restoreAvailable.height())));
            QVERIFY(restored.width() <= restoreAvailable.width());
            QVERIFY(restored.height() <= restoreAvailable.height());
            QVERIFY(restored.width() >= qMin(widget->minimumSize().width(),
                                             restoreAvailable.width()));
            QVERIFY(restored.height() >= qMin(widget->minimumSize().height(),
                                              restoreAvailable.height()));
            QCoreApplication::processEvents();
            // offscreen 插件对任何 show() 都强制激活窗口，真机平台才验证不抢焦点。
            if (QApplication::platformName() != QLatin1String("offscreen"))
                QVERIFY(!widget->isActiveWindow());
            // 还原过程（含夹紧后的几何事件）不得把夹紧结果写回原保存值。
            QTest::qWait(SaveDebounceMs + 150);
            QCOMPARE(Settings::instance().desktopWidgetGeometry(), offscreenGeometry);
            QCOMPARE(Settings::instance().desktopWidgetScope(), QStringLiteral("all"));
            QVERIFY(Settings::instance().desktopWidgetShowCompleted());
            QVERIFY(Settings::instance().desktopWidgetOpen());
            QVERIFY(widget->windowFlags().testFlag(Qt::WindowStaysOnBottomHint));

            // 已显示但置底的实例也能从托盘召回，不必先关窗。
            QAction *entry = trayDesktopWidgetAction(app);
            QVERIFY(entry);
            entry->trigger();
            QCOMPARE(topLevelTodayWidgets().size(), 1);
            QCOMPARE(topLevelTodayWidgets().first(), widget);
            QVERIFY(!widget->windowFlags().testFlag(Qt::WindowStaysOnBottomHint));
            QVERIFY(!widget->windowFlags().testFlag(Qt::WindowStaysOnTopHint));

            // 显式关窗：立即落盘为未打开，不再自动恢复。
            QSignalSpy closed(widget, &TodayWidget::closed);
            QVERIFY(widget->close());
            QTRY_COMPARE(closed.count(), 1);
            QVERIFY(!widget->isVisible());
            QVERIFY(!Settings::instance().desktopWidgetOpen());

            // 同进程再次从托盘打开仍复用同一单例。
            entry->trigger();
            QCOMPARE(topLevelTodayWidgets().size(), 1);
            QCOMPARE(topLevelTodayWidgets().first(), widget);
            QVERIFY(widget->isVisible());
            QVERIFY(Settings::instance().desktopWidgetOpen());
            QVERIFY(widget->close());
            QTRY_VERIFY(!widget->isVisible());
            QVERIFY(!Settings::instance().desktopWidgetOpen());

            app.shutdown();
            QVERIFY(!Database::instance().isOpen());
        }
        QVERIFY(!Settings::instance().desktopWidgetOpen());
        {
            KylinMemoApp app;
            QString error;
            QVERIFY2(app.init(&error, true, true), qPrintable(error));
            QCOMPARE(topLevelTodayWidgets().size(), 0);
            QVERIFY(!Settings::instance().desktopWidgetOpen());
            app.shutdown();
            QVERIFY(!Database::instance().isOpen());
        }
    }
};

QTEST_MAIN(WebDesktopTest)
#include "tst_webdesktop.moc"
