#include "app/TaskStore.h"
#include "db/Database.h"
#include "ui/TodayWidget.h"
#include "ui/design/ThemeManager.h"

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>
#include <memory>

using namespace kl;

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

private slots:
    void initTestCase() {
        QVERIFY(m_settings.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                           QStringLiteral("kylinlist"), QStringLiteral("kylinlist"));
        settings.setValue(QStringLiteral("appearance/theme"), QStringLiteral("light"));
        ThemeManager::instance().applyBootstrap(*qApp);
    }

    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(m_dir->isValid());
        QVERIFY(qputenv("KYLINLIST_DATA_DIR", m_dir->path().toUtf8()));
        QString error;
        QVERIFY2(Database::instance().openAt(m_dir->filePath(QStringLiteral("today.db")), &error), qPrintable(error));
        m_store.reset(new TaskStore(Database::instance().connection()));
        QVERIFY2(m_store->load(&error), qPrintable(error));
        m_today = toAppTime(appNow()).date();
    }

    void cleanup() {
        m_store.reset();
        Database::instance().close();
        qunsetenv("KYLINLIST_DATA_DIR");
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
        QVERIFY(!m_store->createTask(QStringLiteral("无日期")).isEmpty());
        QVERIFY(!m_store->createNote(QStringLiteral("笔记")).isEmpty());
        QVERIFY(m_store->setCompleted(task(QStringLiteral("已完成")), true));
        QVERIFY(m_store->abandonTask(task(QStringLiteral("已放弃"), -1)));
        QVERIFY(m_store->trashTask(task(QStringLiteral("回收站"))));
        const QString list = m_store->createList(QStringLiteral("历史清单"));
        QVERIFY(!task(QStringLiteral("已归档"), -1, list).isEmpty());
        QVERIFY(m_store->setListArchived(list, true));

        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>(QStringLiteral("TodayTasks"));
        QVERIFY(tree);
        QCOMPARE(tree->topLevelItemCount(), 3);
        QCOMPARE(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(), timed);
        QVERIFY(tree->topLevelItem(0)->text(1).contains(QStringLiteral("00:15")));
        QCOMPARE(tree->topLevelItem(1)->data(0, Qt::UserRole).toString(), late);
        QVERIFY(tree->topLevelItem(1)->text(1).contains(QStringLiteral("已过期")));
        QCOMPARE(tree->topLevelItem(1)->foreground(1).color(), ThemeManager::instance().color(ds::ColorToken::Overdue));
        QCOMPARE(tree->topLevelItem(2)->data(0, Qt::UserRole).toString(), today);
        QVERIFY(m_store->setListArchived(list, false));
        QTRY_COMPARE(tree->topLevelItemCount(), 4);
        QVERIFY(m_store->setListArchived(list, true));
        QTRY_COMPARE(tree->topLevelItemCount(), 3);
    }

    void quickAddAndCheckThroughSharedStore() {
        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>();
        auto* empty = widget.findChild<QLabel*>(QStringLiteral("TodayEmpty"));
        auto* input = widget.findChild<QLineEdit*>();
        auto* add = widget.findChild<QPushButton*>();
        QVERIFY(tree && empty && input && add);
        QVERIFY(empty->isVisible() && !tree->isVisible());
        input->setText(QStringLiteral("   "));
        QVERIFY(!add->isEnabled());
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(m_store->entities().isEmpty());
        input->setText(QStringLiteral("  今日安排  "));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(tree->topLevelItemCount(), 1);
        QVERIFY(input->text().isEmpty());
        QVERIFY(!empty->isVisible() && tree->isVisible());
        const QString id = tree->topLevelItem(0)->data(0, Qt::UserRole).toString();
        const Entity added = m_store->entity(id);
        QCOMPARE(added.title, QStringLiteral("今日安排"));
        QCOMPARE(added.allDayDate, m_today);
        QCOMPARE(added.listId, m_store->inboxListId());
        QVERIFY(!added.dueAt.isValid());
        tree->setCurrentItem(tree->topLevelItem(0), 0);
        QTest::keyClick(tree, Qt::Key_Space);
        QTRY_VERIFY(m_store->entity(id).completed);
        QTRY_VERIFY(empty->isVisible());
        QCOMPARE(tree->topLevelItemCount(), 0);
        input->setText(QStringLiteral("另一项任务"));
        QTest::mouseClick(add, Qt::LeftButton);
        QTRY_COMPARE(tree->topLevelItemCount(), 1);
        QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("另一项任务"));
    }

    void independentWindowOpensByIdAndRetainsDraftOnClose() {
        const QString id = task(QStringLiteral("双击查看"));
        QWidget parent;
        TodayWidget widget(m_store.get(), &parent);
        QVERIFY(widget.isWindow());
        QVERIFY(!widget.testAttribute(Qt::WA_QuitOnClose));
        QVERIFY(!widget.testAttribute(Qt::WA_DeleteOnClose));
        QVERIFY(!widget.windowFlags().testFlag(Qt::FramelessWindowHint));
        widget.show();
        widget.resize(400, 300);
        QCOMPARE(widget.size(), QSize(400, 300));
        auto* tree = widget.findChild<QTreeWidget*>();
        auto* input = widget.findChild<QLineEdit*>();
        QVERIFY(tree && input);
        QTRY_VERIFY(tree->isVisible() && tree->topLevelItemCount() == 1);
        QSignalSpy opened(&widget, &TodayWidget::taskOpenRequested);
        const QPoint point = tree->visualItemRect(tree->topLevelItem(0)).center();
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(opened.count(), 0);
        QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().toString(), id);
        QVERIFY(!m_store->entity(id).completed);

        input->setText(QStringLiteral("尚未提交"));
        QVERIFY(!task(QStringLiteral("其他窗口新建")).isEmpty());
        QTRY_COMPARE(tree->topLevelItemCount(), 2);
        QCOMPARE(input->text(), QStringLiteral("尚未提交"));
        QVERIFY(widget.close());
        QVERIFY(!widget.isVisible());
        QVERIFY(m_store->setCompleted(id, true));
        widget.show();
        QCOMPARE(tree->topLevelItemCount(), 1);
        QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("其他窗口新建"));
        QCOMPARE(input->text(), QStringLiteral("尚未提交"));
    }

    void staleRowCannotCompleteAnAbandonedTask() {
        const QString id = task(QStringLiteral("状态已变化"));
        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>();
        QVERIFY(tree && tree->topLevelItemCount() == 1);
        QVERIFY(m_store->abandonTask(id));
        // 模拟另一入口已修改任务，但此窗口仍显示上一个事件循环的行。
        tree->topLevelItem(0)->setCheckState(0, Qt::Checked);
        QTRY_COMPARE(tree->topLevelItemCount(), 0);
        QVERIFY(m_store->entity(id).status == TaskStatus::Abandoned);
    }

    void failedWriteRetainsInputAndRestoresCheckbox() {
        const QString id = task(QStringLiteral("不能完成"));
        TodayWidget widget(m_store.get());
        widget.show();
        auto* tree = widget.findChild<QTreeWidget*>();
        auto* input = widget.findChild<QLineEdit*>();
        auto* error = widget.findChild<QLabel*>(QStringLiteral("TodayError"));
        QVERIFY(tree && input && error && tree->topLevelItemCount() == 1);
        QSqlQuery query(Database::instance().connection());
        QVERIFY(query.exec(QStringLiteral("PRAGMA query_only = ON")));
        input->setText(QStringLiteral("不能添加"));
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(input->text(), QStringLiteral("不能添加"));
        QCOMPARE(m_store->entities().size(), 1);
        QVERIFY(error->isVisible());
        tree->topLevelItem(0)->setCheckState(0, Qt::Checked);
        QTRY_COMPARE(tree->topLevelItem(0)->checkState(0), Qt::Unchecked);
        QVERIFY(!m_store->entity(id).completed);
        QVERIFY(query.exec(QStringLiteral("PRAGMA query_only = OFF")));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(tree->topLevelItemCount(), 2);
        QVERIFY(input->text().isEmpty() && !error->isVisible());
    }
};

QTEST_MAIN(TodayWidgetTest)
#include "tst_todaywidget.moc"
