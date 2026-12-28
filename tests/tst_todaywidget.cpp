#include "UiCompat.h"
#include "app/TaskStore.h"
#include "db/Database.h"
#include "ui/AppIcons.h"
#include "ui/DatePickerPopup.h"
#include "ui/PopupMenu.h"
#include "ui/ResizeGrip.h"
#include "ui/TodayWidget.h"
#include "ui/design/ThemeManager.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest>
#include <memory>

using namespace kl;

namespace {

int itemCount(QTreeWidget* tree) {
    if (!tree) return 0;
    int count = 0;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        count += tree->topLevelItem(i)->childCount();
    return count;
}

QTreeWidgetItem* sectionItem(QTreeWidget* tree, const QString& title) {
    if (!tree) return nullptr;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        if (tree->topLevelItem(i)->text(0) == title) return tree->topLevelItem(i);
    return nullptr;
}

QTreeWidgetItem* itemById(QTreeWidget* tree, const QString& id) {
    if (!tree) return nullptr;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* section = tree->topLevelItem(i);
        for (int j = 0; j < section->childCount(); ++j) {
            if (section->child(j)->data(0, Qt::UserRole).toString() == id)
                return section->child(j);
        }
    }
    return nullptr;
}

QStringList sectionTitles(QTreeWidget* tree) {
    QStringList titles;
    if (!tree) return titles;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        titles << tree->topLevelItem(i)->text(0);
    return titles;
}

QToolButton* scopeRow(PopupMenu* menu, const QString& key) {
    if (!menu) return nullptr;
    for (QToolButton* row : menu->findChildren<QToolButton*>(
             QStringLiteral("TodayScopeOption"))) {
        if (row->property("scopeKey").toString() == key) return row;
    }
    return nullptr;
}

QPushButton* visibleButton(QWidget* root, const QString& objectName,
                           const QString& text = QString()) {
    if (!root) return nullptr;
    for (QPushButton* button : root->findChildren<QPushButton*>(objectName)) {
        if (!button->isVisibleTo(root)) continue;
        if (!text.isEmpty() && button->text() != text) continue;
        return button;
    }
    return nullptr;
}

DatePickerPopup* openQuickPicker(TodayWidget& widget, QToolButton* dateButton) {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QTest::mouseClick(dateButton, Qt::LeftButton);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const QList<DatePickerPopup*> pickers = widget.findChildren<DatePickerPopup*>();
    return pickers.isEmpty() ? nullptr : pickers.last();
}

}  // namespace

class TodayWidgetTest : public QObject {
    Q_OBJECT
private:
    QTemporaryDir m_settings;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<TaskStore> m_store;
    QDate m_today;

    QString task(const QString& title, int dayOffset = 0, const QString& list = QString()) {
        return m_store->createTask(title, list, {}, {}, m_today.addDays(dayOffset));
    }

    QString undatedTask(const QString& title, const QString& list = QString()) {
        return m_store->createTask(title, list);
    }

    QDate localDate(const QDateTime& utc) const {
        return toAppTime(utc).date();
    }

    Entity entityByTitle(const QString& title) const {
        for (const Entity& entity : m_store->entities())
            if (entity.title == title) return entity;
        return Entity();
    }

private slots:
    void initTestCase() {
        QVERIFY(m_settings.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                           QStringLiteral("kylinmemo"), QStringLiteral("kylinmemo"));
        settings.setValue(QStringLiteral("appearance/theme"), QStringLiteral("light"));
        ThemeManager::instance().applyBootstrap(*qApp);
    }

    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(m_dir->isValid());
        QVERIFY(qputenv("KYLINMEMO_DATA_DIR", m_dir->path().toUtf8()));
        QString error;
        QVERIFY2(Database::instance().openAt(QDir(m_dir->path()).filePath(QStringLiteral("today.db")), &error),
                 qPrintable(error));
        m_store.reset(new TaskStore(Database::instance().connection()));
        QVERIFY2(m_store->load(&error), qPrintable(error));
        m_today = toAppTime(appNow()).date();
    }

    void cleanup() {
        m_store.reset();
        Database::instance().close();
        qunsetenv("KYLINMEMO_DATA_DIR");
        m_dir.reset();
    }

    void showsTodayAndOverdueInApplicationTime() {
        const QString late = task(QStringLiteral("补交记录"), -2);
        const QString today = task(QStringLiteral("整理资料"));
        const QString timed = m_store->createTask(QStringLiteral("带时间的任务"));
        Entity item = m_store->entity(timed);
        item.dueAt = QDateTime(m_today, QTime(0, 15), appTimeZone()).toUTC();
        QVERIFY(m_store->saveTask(item));
        QVERIFY(m_store->setPinnedAt(timed, appNow()));
        QVERIFY(!task(QStringLiteral("明天"), 1).isEmpty());
        QVERIFY(!undatedTask(QStringLiteral("无日期")).isEmpty());
        QVERIFY(!m_store->createNote(QStringLiteral("笔记")).isEmpty());
        QVERIFY(m_store->setCompleted(task(QStringLiteral("已完成")), true));
        QVERIFY(m_store->abandonTask(task(QStringLiteral("已放弃"), -1)));
        QVERIFY(m_store->trashTask(task(QStringLiteral("回收站"))));
        const QString list = m_store->createList(QStringLiteral("历史清单"));
        const QString archivedTask = task(QStringLiteral("已归档"), -1, list);
        QVERIFY(!archivedTask.isEmpty());
        QVERIFY(m_store->setListArchived(list, true));

        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>(QStringLiteral("TodayTasks"));
        QVERIFY(tree);
        QCOMPARE(sectionTitles(tree), QStringList({QStringLiteral("已置顶"), QStringLiteral("过去7天")}));
        QCOMPARE(itemCount(tree), 3);

        QTreeWidgetItem* pinned = sectionItem(tree, QStringLiteral("已置顶"));
        QVERIFY(pinned && pinned->childCount() == 1);
        QCOMPARE(pinned->child(0)->data(0, Qt::UserRole).toString(), timed);
        QVERIFY(pinned->child(0)->text(1).contains(QStringLiteral("00:15")));

        QTreeWidgetItem* past7 = sectionItem(tree, QStringLiteral("过去7天"));
        QVERIFY(past7 && past7->childCount() == 2);
        QCOMPARE(past7->child(0)->data(0, Qt::UserRole).toString(), late);
        QCOMPARE(past7->child(0)->text(1),
                 m_today.addDays(-2).toString(QStringLiteral("M月d日")));
        QVERIFY(past7->child(0)->toolTip(0).contains(QStringLiteral("已过期")));
        QCOMPARE(past7->child(0)->foreground(1).color(),
                 ThemeManager::instance().color(ds::ColorToken::Overdue));
        QCOMPARE(past7->child(1)->data(0, Qt::UserRole).toString(), today);
        QVERIFY(past7->child(1)->text(1).contains(QStringLiteral("今天")));

        QVERIFY(m_store->setListArchived(list, false));
        QTRY_COMPARE(itemCount(tree), 4);
        QVERIFY(itemById(tree, archivedTask));
        QVERIFY(m_store->setListArchived(list, true));
        QTRY_COMPARE(itemCount(tree), 3);
        QVERIFY(!itemById(tree, archivedTask));
    }

    void quickAddAndCheckThroughSharedStore() {
        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>();
        auto* empty = widget.findChild<QLabel*>(QStringLiteral("TodayEmpty"));
        auto* input = widget.findChild<QLineEdit*>(QStringLiteral("TodayQuickAdd"));
        auto* add = widget.findChild<QPushButton*>(QStringLiteral("TodayAdd"));
        QVERIFY(tree && empty && input && add);
        QVERIFY(empty->isVisible() && !tree->isVisible());
        input->setText(QStringLiteral("   "));
        QVERIFY(!add->isEnabled());
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(m_store->entities().isEmpty());
        input->setText(QStringLiteral("  今日安排  "));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(itemCount(tree), 1);
        QVERIFY(input->text().isEmpty());
        QVERIFY(!empty->isVisible() && tree->isVisible());
        QCOMPARE(m_store->entities().size(), 1);
        const QString id = m_store->entities().first().id;
        const Entity added = m_store->entity(id);
        QCOMPARE(added.title, QStringLiteral("今日安排"));
        QCOMPARE(added.allDayDate, m_today);
        QCOMPARE(added.listId, m_store->inboxListId());
        QVERIFY(!added.dueAt.isValid());

        QTreeWidgetItem* item = itemById(tree, id);
        QVERIFY(item);
        tree->setCurrentItem(item, 0);
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Space);
        QTRY_VERIFY(m_store->entity(id).completed);
        QTRY_VERIFY(empty->isVisible());
        QTRY_COMPARE(itemCount(tree), 0);
        QCOMPARE(tree->topLevelItemCount(), 0);

        input->setText(QStringLiteral("另一项任务"));
        QTest::mouseClick(add, Qt::LeftButton);
        QTRY_COMPARE(itemCount(tree), 1);
        QTreeWidgetItem* second = tree->topLevelItem(0)->child(0);
        QVERIFY(second);
        QCOMPARE(second->text(0), QStringLiteral("另一项任务"));
    }

    void compactPresentationKeepsDateAndSubmissionAccessible() {
        const QString name = QStringLiteral("项目交付与离线验收的长清单标题用于检查窄窗");
        const QString list = m_store->createList(name);
        const QString id = task(QStringLiteral("这是一条很长的任务标题而日期不应该被正文挤掉"), -3, list);
        const QString second = task(QStringLiteral("第二条待办"), -2, list);
        QVERIFY(!id.isEmpty() && !second.isEmpty());
        TodayWidget widget(m_store.get());
        widget.restorePresentation(QStringLiteral("list:") + list, QRect(100, 100, 300, 410), false);
        widget.raiseTemporarily();
        auto* heading = widget.findChild<QToolButton*>(QStringLiteral("TodayScopeButton"));
        auto* more = widget.findChild<QToolButton*>(QStringLiteral("TodayMoreButton"));
        auto* row = widget.findChild<QWidget*>(QStringLiteral("TodayQuickRow"));
        auto* input = widget.findChild<QLineEdit*>(QStringLiteral("TodayQuickAdd"));
        auto* date = widget.findChild<QToolButton*>(QStringLiteral("TodayDateButton"));
        auto* add = widget.findChild<QPushButton*>(QStringLiteral("TodayAdd"));
        auto* tree = widget.findChild<QTreeWidget*>(QStringLiteral("TodayTasks"));
        QVERIFY(heading && more && row && input && date && add && tree);
        QCOMPARE(widget.width(), 300);
        QCOMPARE(heading->text(), name);
        QVERIFY(heading->toolTip().contains(name));
        QVERIFY(heading->geometry().right() < more->geometry().left());
        QVERIFY(heading->width() < kl::textWidth(heading->fontMetrics(), name));
        const QTreeWidgetItem* item = itemById(tree, id);
        QVERIFY(item);
        QVERIFY(tree->columnWidth(1) >= kl::textWidth(QFontMetrics(item->font(1)), item->text(1)) + 10);
        QVERIFY(add->isHidden());

        more->setFocus();
        QTRY_VERIFY(!row->property("focused").toBool());
        input->setFocus();
        QTRY_VERIFY(row->property("focused").toBool());
        date->setFocus();
        QVERIFY(row->property("focused").toBool());
        auto* picker = openQuickPicker(widget, date);
        QVERIFY(picker && picker->isVisible());
        QVERIFY(row->property("focused").toBool());
        QVERIFY(date->property("accent").toBool());
        picker->reject();

        input->setText(QStringLiteral("点击图标提交"));
        QVERIFY(add->isVisible() && add->isEnabled() && !add->icon().isNull());
        QCOMPARE(add->accessibleName(), QStringLiteral("添加任务"));
        QTest::mouseClick(add, Qt::LeftButton);
        QTRY_COMPARE(itemCount(tree), 3);
        QCOMPARE(entityByTitle(QStringLiteral("点击图标提交")).listId, list);
        QVERIFY(add->isHidden() && input->text().isEmpty());
    }

    void independentWindowOpensByIdAndRetainsDraftOnClose() {
        const QString id = task(QStringLiteral("双击查看"));
        QWidget parent;
        TodayWidget widget(m_store.get(), &parent);
        QVERIFY(widget.isWindow());
        QVERIFY(!widget.testAttribute(Qt::WA_QuitOnClose));
        QVERIFY(!widget.testAttribute(Qt::WA_DeleteOnClose));
        QVERIFY(!widget.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        QVERIFY(widget.windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(widget.windowFlags().testFlag(Qt::WindowStaysOnBottomHint));
        QVERIFY(widget.testAttribute(Qt::WA_TranslucentBackground));
        widget.show();
        widget.resize(400, 300);
        QCOMPARE(widget.size(), QSize(400, 300));
        auto* tree = widget.findChild<QTreeWidget*>();
        auto* input = widget.findChild<QLineEdit*>();
        QVERIFY(tree && input);
        QTRY_VERIFY(tree->isVisible() && itemCount(tree) == 1);
        QSignalSpy opened(&widget, &TodayWidget::taskOpenRequested);
        QTreeWidgetItem* item = itemById(tree, id);
        QVERIFY(item);
        const QPoint point = tree->visualItemRect(item).center();
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(opened.count(), 0);
        QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().toString(), id);
        QVERIFY(!m_store->entity(id).completed);

        input->setText(QStringLiteral("尚未提交"));
        QVERIFY(!task(QStringLiteral("其他窗口新建")).isEmpty());
        QTRY_COMPARE(itemCount(tree), 2);
        QCOMPARE(input->text(), QStringLiteral("尚未提交"));
        QSignalSpy closedSpy(&widget, &TodayWidget::closed);
        widget.hide();
        QCOMPARE(closedSpy.count(), 0);
        widget.show();
        QVERIFY(widget.close());
        QCOMPARE(closedSpy.count(), 1);
        QVERIFY(!widget.isVisible());
        QVERIFY(m_store->setCompleted(id, true));
        widget.show();
        QTRY_COMPARE(itemCount(tree), 1);
        QCOMPARE(input->text(), QStringLiteral("尚未提交"));
    }

    void checkboxMouseClickTogglesExactlyOnce() {
        const QString id = task(QStringLiteral("点击完成"));
        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>(QStringLiteral("TodayTasks"));
        QVERIFY(tree);
        QTRY_COMPARE(itemCount(tree), 1);
        QTreeWidgetItem* item = itemById(tree, id);
        QVERIFY(item);
        const QRect row = tree->visualItemRect(item);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(row.left() + 10, row.center().y()));
        QTRY_VERIFY(m_store->entity(id).completed);
        QTRY_COMPARE(itemCount(tree), 0);
        QVERIFY(m_store->entity(id).completed);
    }

    void staleRowCannotCompleteAnAbandonedTask() {
        const QString id = task(QStringLiteral("状态已变化"));
        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>();
        QVERIFY(tree);
        QTRY_COMPARE(itemCount(tree), 1);
        QVERIFY(m_store->abandonTask(id));
        // 模拟另一入口已修改任务，但此窗口仍显示上一个事件循环的行。
        QTreeWidgetItem* stale = itemById(tree, id);
        QVERIFY(stale);
        stale->setCheckState(0, Qt::Checked);
        QTRY_COMPARE(itemCount(tree), 0);
        QVERIFY(m_store->entity(id).status == TaskStatus::Abandoned);
    }

    void failedWriteRetainsInputAndRestoresCheckbox() {
        const QString id = task(QStringLiteral("不能完成"));
        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>();
        auto* input = widget.findChild<QLineEdit*>(QStringLiteral("TodayQuickAdd"));
        auto* error = widget.findChild<QLabel*>(QStringLiteral("TodayError"));
        QVERIFY(tree && input && error);
        QTRY_COMPARE(itemCount(tree), 1);
        QSqlQuery query(Database::instance().connection());
        QVERIFY(query.exec(QStringLiteral("PRAGMA query_only = ON")));
        input->setText(QStringLiteral("不能添加"));
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(input->text(), QStringLiteral("不能添加"));
        QCOMPARE(m_store->entities().size(), 1);
        QVERIFY(error->isVisible());
        QTreeWidgetItem* item = itemById(tree, id);
        QVERIFY(item);
        item->setCheckState(0, Qt::Checked);
        QTRY_VERIFY(itemById(tree, id) && itemById(tree, id)->checkState(0) == Qt::Unchecked);
        QVERIFY(!m_store->entity(id).completed);
        QVERIFY(query.exec(QStringLiteral("PRAGMA query_only = OFF")));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(itemCount(tree), 2);
        QVERIFY(input->text().isEmpty() && !error->isVisible());
    }

    void restorePresentationValidatesScopeAndAppliesGeometry() {
        const QString list = m_store->createList(QStringLiteral("项目清单"));
        const QString archived = m_store->createList(QStringLiteral("归档清单"));
        QVERIFY(m_store->setListArchived(archived, true));
        TodayWidget widget(m_store.get());
        widget.show();
        QCOMPARE(widget.scopeKey(), QStringLiteral("today"));
        QVERIFY(!widget.showCompleted());
        QSignalSpy changed(&widget, &TodayWidget::presentationChanged);

        widget.restorePresentation(QStringLiteral("bogus"), QRect(), false);
        QCOMPARE(widget.scopeKey(), QStringLiteral("inbox"));
        widget.restorePresentation(QStringLiteral("list:") + list, QRect(), true);
        QCOMPARE(widget.scopeKey(), QStringLiteral("list:") + list);
        QVERIFY(widget.showCompleted());
        auto* scopeButton = widget.findChild<QToolButton*>(QStringLiteral("TodayScopeButton"));
        QVERIFY(scopeButton);
        QCOMPARE(scopeButton->text(), QStringLiteral("项目清单"));
        QVERIFY(m_store->setListArchived(archived, false));
        QVERIFY(m_store->setListArchived(archived, true));
        widget.restorePresentation(QStringLiteral("list:") + archived, QRect(), false);
        QCOMPARE(widget.scopeKey(), QStringLiteral("inbox"));
        widget.restorePresentation(QStringLiteral("list:") + m_store->inboxListId(), QRect(), false);
        QCOMPARE(widget.scopeKey(), QStringLiteral("inbox"));
        widget.restorePresentation(QStringLiteral("list:not-a-uuid"), QRect(), false);
        QCOMPARE(widget.scopeKey(), QStringLiteral("inbox"));

        const QRect geometry(40, 50, 360, 420);
        widget.restorePresentation(QStringLiteral("today"), geometry, false);
        QCOMPARE(widget.scopeKey(), QStringLiteral("today"));
        QVERIFY(!widget.showCompleted());
        QCOMPARE(widget.geometry(), geometry);
        QCOMPARE(changed.count(), 0);

        // 清单在显示期间被归档时，刷新自动回退收集箱并通知 App。
        const QString active = m_store->createList(QStringLiteral("会归档"));
        QVERIFY(!task(QStringLiteral("清单任务"), 0, active).isEmpty());
        widget.restorePresentation(QStringLiteral("list:") + active, QRect(), false);
        QTRY_COMPARE(itemCount(widget.findChild<QTreeWidget*>()), 1);
        QVERIFY(m_store->setListArchived(active, true));
        QTRY_COMPARE(widget.scopeKey(), QStringLiteral("inbox"));
        QVERIFY(changed.count() >= 1);
    }

    void scopeMenuSwitchesAndBlocksOnDraft() {
        const QString work = m_store->createList(QStringLiteral("工作"));
        const QString inboxTask = undatedTask(QStringLiteral("收集箱无日期"));
        const QString workTask = undatedTask(QStringLiteral("工作无日期"), work);
        TodayWidget widget(m_store.get());
        widget.show();
        QTRY_COMPARE(itemCount(widget.findChild<QTreeWidget*>()), 0);
        QSignalSpy changed(&widget, &TodayWidget::presentationChanged);
        auto* scopeButton = widget.findChild<QToolButton*>(QStringLiteral("TodayScopeButton"));
        auto* input = widget.findChild<QLineEdit*>(QStringLiteral("TodayQuickAdd"));
        auto* error = widget.findChild<QLabel*>(QStringLiteral("TodayError"));
        QVERIFY(scopeButton && input && error);

        QTest::mouseClick(scopeButton, Qt::LeftButton);
        auto* menu = widget.findChild<PopupMenu*>(QStringLiteral("TodayScopeMenu"));
        QVERIFY(menu);
        QTRY_VERIFY(menu->isVisible());
        QToolButton* workRow = scopeRow(menu, QStringLiteral("list:") + work);
        QVERIFY(workRow);
        QTest::mouseClick(workRow, Qt::LeftButton);
        QTRY_COMPARE(widget.scopeKey(), QStringLiteral("list:") + work);
        QCOMPARE(scopeButton->text(), QStringLiteral("工作"));
        QCOMPARE(changed.count(), 1);
        QTRY_VERIFY(itemById(widget.findChild<QTreeWidget*>(), workTask));
        QVERIFY(!itemById(widget.findChild<QTreeWidget*>(), inboxTask));

        input->setText(QStringLiteral("留给工作的草稿"));
        QTest::mouseClick(scopeButton, Qt::LeftButton);
        QTRY_VERIFY(menu->isVisible());
        QToolButton* todayRow = scopeRow(menu, QStringLiteral("today"));
        QVERIFY(todayRow);
        QTest::mouseClick(todayRow, Qt::LeftButton);
        QTRY_VERIFY(menu->isHidden());
        QCOMPARE(widget.scopeKey(), QStringLiteral("list:") + work);
        QCOMPARE(input->text(), QStringLiteral("留给工作的草稿"));
        QVERIFY(error->isVisible());
        QVERIFY(error->text().contains(QStringLiteral("草稿")));
        QCOMPARE(changed.count(), 1);

        input->clear();
        QTRY_VERIFY(!error->isVisible());
        QTest::mouseClick(scopeButton, Qt::LeftButton);
        QTRY_VERIFY(menu->isVisible());
        todayRow = scopeRow(menu, QStringLiteral("today"));
        QVERIFY(todayRow);
        QTest::mouseClick(todayRow, Qt::LeftButton);
        QTRY_COMPARE(widget.scopeKey(), QStringLiteral("today"));
        QCOMPARE(scopeButton->text(), QStringLiteral("今天"));
        QCOMPARE(changed.count(), 2);
        QVERIFY(!itemById(widget.findChild<QTreeWidget*>(), inboxTask));
    }

    void scopeMenuFitsScreenAndScrollsLongLists() {
        QString lastId;
        for (int i = 0; i < 42; ++i) {
            const QString id = m_store->createList(QStringLiteral("清单 %1").arg(i + 1));
            QVERIFY(!id.isEmpty());
            lastId = id;
        }
        TodayWidget widget(m_store.get());
        widget.show();
        auto* scopeButton = widget.findChild<QToolButton*>(QStringLiteral("TodayScopeButton"));
        QVERIFY(scopeButton);
        QTest::mouseClick(scopeButton, Qt::LeftButton);
        auto* menu = widget.findChild<PopupMenu*>(QStringLiteral("TodayScopeMenu"));
        QVERIFY(menu);
        QTRY_VERIFY(menu->isVisible());
        QScreen* screen = QGuiApplication::primaryScreen();
        QVERIFY(screen);
        QVERIFY2(menu->height() <= screen->availableGeometry().height(),
                 qPrintable(QStringLiteral("menu %1 > screen %2")
                                .arg(menu->height())
                                .arg(screen->availableGeometry().height())));
        auto* scroll = menu->findChild<QScrollArea*>(QStringLiteral("TodayScopeScroll"));
        QVERIFY(scroll);
        QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        QToolButton* lastRow = scopeRow(menu, QStringLiteral("list:") + lastId);
        QVERIFY(lastRow);
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        QCoreApplication::processEvents();
        const QRect rowRect(lastRow->mapTo(scroll->viewport(), QPoint(0, 0)),
                            lastRow->size());
        QVERIFY2(scroll->viewport()->rect().intersects(rowRect),
                 qPrintable(QStringLiteral("row %1,%2 %3x%4 viewport %5x%6 scroll %7/%8 content %9x%10")
                                .arg(rowRect.x()).arg(rowRect.y())
                                .arg(rowRect.width()).arg(rowRect.height())
                                .arg(scroll->viewport()->width()).arg(scroll->viewport()->height())
                                .arg(scroll->verticalScrollBar()->value())
                                .arg(scroll->verticalScrollBar()->maximum())
                                .arg(scroll->widget()->width()).arg(scroll->widget()->height())));
        menu->hide();
    }

    void groupsCollapseCompletedAndRows() {
        const QString pinned = task(QStringLiteral("置顶任务"), 0);
        QVERIFY(m_store->setPinnedAt(pinned, appNow()));
        const QString recent = task(QStringLiteral("近期任务"), -2);
        const QString earlier = task(QStringLiteral("更早任务"), -10);
        const QString future = task(QStringLiteral("未来任务"), 3);
        const QString completed = task(QStringLiteral("已完成任务"), 0);
        QVERIFY(m_store->setCompleted(completed, true));
        const QString undated = undatedTask(QStringLiteral("无日期任务"));
        const QString note = m_store->createNote(QStringLiteral("一条笔记"));

        TodayWidget widget(m_store.get());
        widget.restorePresentation(QStringLiteral("all"), QRect(), false);
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>(QStringLiteral("TodayTasks"));
        auto* more = widget.findChild<QToolButton*>(QStringLiteral("TodayMoreButton"));
        QVERIFY(tree && more);
        QTRY_COMPARE(sectionTitles(tree),
                     QStringList({QStringLiteral("已置顶"), QStringLiteral("过去7天"),
                                  QStringLiteral("更早"), QStringLiteral("未来"),
                                  QStringLiteral("无日期")}));
        QVERIFY(itemById(tree, pinned));
        QVERIFY(itemById(tree, recent));
        QVERIFY(itemById(tree, earlier));
        QVERIFY(itemById(tree, future));
        QVERIFY(itemById(tree, undated));
        QVERIFY(itemById(tree, note));
        QVERIFY(!itemById(tree, completed));

        QTreeWidgetItem* noteItem = itemById(tree, note);
        QVERIFY(noteItem);
        QVERIFY(!noteItem->flags().testFlag(Qt::ItemIsUserCheckable));
        QTreeWidgetItem* recentItem = itemById(tree, recent);
        QVERIFY(recentItem);
        QVERIFY(recentItem->flags().testFlag(Qt::ItemIsUserCheckable));
        QVERIFY(!recentItem->text(1).isEmpty());
        QVERIFY(!recentItem->text(1).contains(QStringLiteral("已过期")));
        QVERIFY(recentItem->toolTip(0).contains(QStringLiteral("已过期")));

        // 折叠分组：点击分组行即可收起，再点展开。
        QTreeWidgetItem* past7 = sectionItem(tree, QStringLiteral("过去7天"));
        QVERIFY(past7 && past7->isExpanded());
        const QPoint past7Point = tree->visualItemRect(past7).center();
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, past7Point);
        QTRY_VERIFY(!past7->isExpanded());
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, past7Point);
        QTRY_VERIFY(past7->isExpanded());

        // 笔记无勾选，双击仍发出打开信号（先于弹层交互，避免 offscreen 弹层抢鼠标）。
        QSignalSpy opened(&widget, &TodayWidget::taskOpenRequested);
        QTreeWidgetItem* freshNote = itemById(tree, note);
        QVERIFY(freshNote);
        tree->scrollToItem(freshNote);
        QCoreApplication::processEvents();
        const QPoint notePoint = tree->visualItemRect(freshNote).center();
        QCOMPARE(tree->itemAt(notePoint), freshNote);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, notePoint);
        QCOMPARE(opened.count(), 0);
        QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, notePoint);
        QTRY_COMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().toString(), note);

        // 更多菜单显示已完成。
        QSignalSpy changed(&widget, &TodayWidget::presentationChanged);
        auto* showCompleted = widget.findChild<QAction*>(
            QStringLiteral("TodayShowCompletedAction"));
        QVERIFY(showCompleted);
        QVERIFY(showCompleted->isCheckable());
        QVERIFY(!showCompleted->isChecked());
        QTest::mouseClick(more, Qt::LeftButton);
        auto* moreMenu = widget.findChild<PopupMenu*>(QStringLiteral("TodayMoreMenu"));
        QVERIFY(moreMenu);
        QTRY_VERIFY(moreMenu->isVisible());
        showCompleted->trigger();
        QTRY_VERIFY(widget.showCompleted());
        QCOMPARE(changed.count(), 1);
        QTRY_COMPARE(sectionTitles(tree).last(), QStringLiteral("已完成"));
        QTreeWidgetItem* done = itemById(tree, completed);
        QVERIFY(done);
        QCOMPARE(done->checkState(0), Qt::Checked);
        QVERIFY(done->flags().testFlag(Qt::ItemIsUserCheckable));

        showCompleted->trigger();
        QTRY_VERIFY(!widget.showCompleted());
        QCOMPARE(changed.count(), 2);
        QTRY_VERIFY(!itemById(tree, completed));
        QTRY_VERIFY(sectionItem(tree, QStringLiteral("已完成")) == nullptr);
        if (moreMenu->isVisible()) moreMenu->hide();
        QCoreApplication::processEvents();
    }

    void scopeQuickAddDefaultsFollowView() {
        const QString list = m_store->createList(QStringLiteral("目标清单"));
        TodayWidget widget(m_store.get());
        widget.show();
        auto* input = widget.findChild<QLineEdit*>(QStringLiteral("TodayQuickAdd"));
        auto* dateButton = widget.findChild<QToolButton*>(QStringLiteral("TodayDateButton"));
        QVERIFY(input && dateButton);
        QCOMPARE(dateButton->text(), QStringLiteral("今天"));

        widget.restorePresentation(QStringLiteral("tomorrow"), QRect(), false);
        input->setText(QStringLiteral("明天添加"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(m_store->entities().size(), 1);
        Entity entity = entityByTitle(QStringLiteral("明天添加"));
        QCOMPARE(entity.title, QStringLiteral("明天添加"));
        QCOMPARE(entity.allDayDate, m_today.addDays(1));
        QVERIFY(!entity.dueAt.isValid());
        QCOMPARE(entity.listId, m_store->inboxListId());

        widget.restorePresentation(QStringLiteral("inbox"), QRect(), false);
        QVERIFY(dateButton->text().isEmpty());
        input->setText(QStringLiteral("收集箱无日期"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(m_store->entities().size(), 2);
        entity = entityByTitle(QStringLiteral("收集箱无日期"));
        QCOMPARE(entity.title, QStringLiteral("收集箱无日期"));
        QVERIFY(!entity.allDayDate.isValid());
        QCOMPARE(entity.listId, m_store->inboxListId());

        widget.restorePresentation(QStringLiteral("list:") + list, QRect(), false);
        input->setText(QStringLiteral("清单任务"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(m_store->entities().size(), 3);
        entity = entityByTitle(QStringLiteral("清单任务"));
        QCOMPARE(entity.title, QStringLiteral("清单任务"));
        QVERIFY(!entity.allDayDate.isValid());
        QCOMPARE(entity.listId, list);

        // next7 不再默认今天：无日期快速添加保存为无日期，并提示当前范围不显示。
        widget.restorePresentation(QStringLiteral("next7"), QRect(), false);
        QVERIFY(dateButton->text().isEmpty());
        input->setText(QStringLiteral("最近7天无日期"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(m_store->entities().size(), 4);
        entity = entityByTitle(QStringLiteral("最近7天无日期"));
        QCOMPARE(entity.title, QStringLiteral("最近7天无日期"));
        QVERIFY(!entity.allDayDate.isValid());
        QVERIFY(!entity.dueAt.isValid());
        QCOMPARE(entity.listId, m_store->inboxListId());
        auto* error = widget.findChild<QLabel*>(QStringLiteral("TodayError"));
        QVERIFY(error && error->isVisible());
        QVERIFY(error->text().contains(QStringLiteral("收集箱")));
    }

    void compactDateQuickAddHonorsPickerChoices() {
        TodayWidget widget(m_store.get());
        widget.show();
        auto* input = widget.findChild<QLineEdit*>(QStringLiteral("TodayQuickAdd"));
        auto* dateButton = widget.findChild<QToolButton*>(QStringLiteral("TodayDateButton"));
        QVERIFY(input && dateButton);

        // 纯日期：选择明天，写入全天日期而不是今天默认值。
        input->setText(QStringLiteral("明天任务"));
        QPointer<DatePickerPopup> picker = openQuickPicker(widget, dateButton);
        QVERIFY(picker);
        QTRY_VERIFY(picker->isVisible());
        QToolButton* tomorrowQuick = nullptr;
        for (QToolButton* button : picker->findChildren<QToolButton*>(
                 QStringLiteral("DatePickerQuick"))) {
            if (button->property("quickIndex").toInt() == 1) tomorrowQuick = button;
        }
        QVERIFY(tomorrowQuick);
        QTest::mouseClick(tomorrowQuick, Qt::LeftButton);
        QPushButton* confirm = visibleButton(picker, QStringLiteral("DatePickerConfirm"));
        QVERIFY(confirm);
        QTest::mouseClick(confirm, Qt::LeftButton);
        QTRY_VERIFY(!picker || !picker->isVisible());
        QVERIFY(dateButton->text().contains(QStringLiteral("明天")));
        QCOMPARE(input->text(), QStringLiteral("明天任务"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(m_store->entities().size(), 1);
        Entity entity = entityByTitle(QStringLiteral("明天任务"));
        QCOMPARE(entity.title, QStringLiteral("明天任务"));
        QCOMPARE(entity.allDayDate, m_today.addDays(1));
        QVERIFY(!entity.dueAt.isValid());
        QVERIFY(entity.reminders.isEmpty());
        QCOMPARE(entity.recurrence, QStringLiteral("none"));

        // 明确清除日期：不能再回落到 today 默认日期。
        input->setText(QStringLiteral("无日期任务"));
        picker = openQuickPicker(widget, dateButton);
        QVERIFY(picker);
        QTRY_VERIFY(picker->isVisible());
        QPushButton* clear = visibleButton(picker, QStringLiteral("DatePickerClear"));
        QVERIFY(clear);
        QTest::mouseClick(clear, Qt::LeftButton);
        QTRY_VERIFY(!picker || !picker->isVisible());
        QCOMPARE(dateButton->text(), QStringLiteral("无日期"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(m_store->entities().size(), 2);
        entity = entityByTitle(QStringLiteral("无日期任务"));
        QCOMPARE(entity.title, QStringLiteral("无日期任务"));
        QVERIFY(!entity.allDayDate.isValid());
        QVERIFY(!entity.dueAt.isValid());

        // 选择时间与提醒：保存用户可见选择，不静默丢弃成纯日期。
        input->setText(QStringLiteral("定时提醒任务"));
        picker = openQuickPicker(widget, dateButton);
        QVERIFY(picker);
        QTRY_VERIFY(picker->isVisible());
        QPushButton* timeEntry = nullptr;
        QPushButton* reminderEntry = nullptr;
        for (QPushButton* entry : picker->findChildren<QPushButton*>(
                 QStringLiteral("DatePickerEntry"))) {
            QString caption;
            for (QLabel* label : entry->findChildren<QLabel*>())
                if (!label->text().isEmpty()) { caption = label->text(); break; }
            if (caption == QStringLiteral("时间")) timeEntry = entry;
            if (caption == QStringLiteral("提醒")) reminderEntry = entry;
        }
        QVERIFY(timeEntry && reminderEntry);
        QTest::mouseClick(timeEntry, Qt::LeftButton);
        QListWidget* timeList = nullptr;
        for (QListWidget* list : picker->findChildren<QListWidget*>(
                 QStringLiteral("DatePickerList"))) {
            if (list->isVisibleTo(picker)) { timeList = list; break; }
        }
        QVERIFY(timeList);
        QListWidgetItem* afternoon = nullptr;
        for (int i = 0; i < timeList->count(); ++i) {
            if (timeList->item(i)->text() == QStringLiteral("14:30"))
                afternoon = timeList->item(i);
        }
        QVERIFY(afternoon);
        QTest::mouseClick(timeList->viewport(), Qt::LeftButton, Qt::NoModifier,
                          timeList->visualItemRect(afternoon).center());
        QTest::mouseClick(reminderEntry, Qt::LeftButton);
        QListWidget* reminderList = nullptr;
        for (QListWidget* list : picker->findChildren<QListWidget*>(
                 QStringLiteral("DatePickerList"))) {
            if (list->isVisibleTo(picker)) { reminderList = list; break; }
        }
        QVERIFY(reminderList);
        QTest::mouseClick(reminderList->viewport(), Qt::LeftButton, Qt::NoModifier,
                          reminderList->visualItemRect(reminderList->item(0)).center());
        confirm = visibleButton(picker, QStringLiteral("DatePickerConfirm"));
        QVERIFY(confirm);
        QTest::mouseClick(confirm, Qt::LeftButton);
        confirm = visibleButton(picker, QStringLiteral("DatePickerConfirm"));
        QVERIFY(confirm);
        QTest::mouseClick(confirm, Qt::LeftButton);
        QTRY_VERIFY(!picker || !picker->isVisible());
        QVERIFY(dateButton->text().contains(QStringLiteral("14:30")));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(m_store->entities().size(), 3);
        entity = entityByTitle(QStringLiteral("定时提醒任务"));
        QCOMPARE(entity.title, QStringLiteral("定时提醒任务"));
        QVERIFY(!entity.allDayDate.isValid());
        QVERIFY(entity.dueAt.isValid());
        QCOMPARE(localDate(entity.dueAt), m_today);
        QCOMPARE(toAppTime(entity.dueAt).time(), QTime(14, 30));
        QCOMPARE(entity.reminders.size(), 1);
        QCOMPARE(toAppTime(entity.reminders.first().triggerAt).time(), QTime(9, 0));
        QCOMPARE(localDate(entity.reminders.first().triggerAt), m_today);
    }

    void dragResizeAndClosedSignal() {
        TodayWidget widget(m_store.get());
        widget.restorePresentation(QStringLiteral("today"), QRect(100, 100, 380, 500), false);
        widget.show();
        auto* header = widget.findChild<QWidget*>(QStringLiteral("TodayHeader"));
        auto* grip = widget.findChild<ResizeGrip*>();
        QVERIFY(header && grip);
        const QRect gripRect = grip->geometry();
        QVERIFY(widget.rect().contains(gripRect));
        QVERIFY(widget.width() - gripRect.right() <= 24);
        QVERIFY(widget.height() - gripRect.bottom() <= 24);
        QSignalSpy changed(&widget, &TodayWidget::presentationChanged);
        const QPoint before = widget.pos();

        const QPoint local = QPoint(header->width() / 2, header->height() / 2);
        const QPoint global = header->mapToGlobal(local);
        const QPoint delta(36, 28);
        {
            QMouseEvent press(QEvent::MouseButtonPress, local, global,
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(header, &press);
            QMouseEvent move(QEvent::MouseMove, local + delta, global + delta,
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(header, &move);
            QMouseEvent release(QEvent::MouseButtonRelease, local + delta, global + delta,
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(header, &release);
        }
        QCoreApplication::processEvents();
        QCOMPARE(widget.pos(), before + delta);
        QVERIFY(changed.count() >= 1);

        const int changesAfterMove = changed.count();
        const QSize oldSize = widget.size();
        const QPoint gripLocal(7, 7);
        const QPoint gripGlobal = grip->mapToGlobal(gripLocal);
        {
            QMouseEvent press(QEvent::MouseButtonPress, gripLocal, gripGlobal,
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(grip, &press);
            QMouseEvent move(QEvent::MouseMove, gripLocal + QPoint(60, 44),
                             gripGlobal + QPoint(60, 44),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(grip, &move);
            QMouseEvent release(QEvent::MouseButtonRelease, gripLocal + QPoint(60, 44),
                                gripGlobal + QPoint(60, 44),
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(grip, &release);
        }
        QCoreApplication::processEvents();
        QVERIFY(widget.width() > oldSize.width());
        QVERIFY(widget.height() > oldSize.height());
        QVERIFY(changed.count() > changesAfterMove);

        QSignalSpy closedSpy(&widget, &TodayWidget::closed);
        widget.hide();
        QCOMPARE(closedSpy.count(), 0);
        widget.show();
        QVERIFY(widget.close());
        QCOMPARE(closedSpy.count(), 1);
        QVERIFY(!widget.isVisible());
    }
};

QTEST_MAIN(TodayWidgetTest)
#include "tst_todaywidget.moc"
