#include "TodayWidget.h"

#include "../app/Branding.h"
#include "../app/TaskStore.h"
#include "../domain/ViewSpec.h"
#include "design/ThemeManager.h"
#include "design/TypeSystem.h"

#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace kl {
namespace {
ViewSpec todayView() {
    ViewSpec view;
    view.scope = ViewScope::Today;
    view.renderer = ViewRenderer::Time;
    return view;
}

QString timeLabel(const Entity& task, const QDate& date, const QDate& today) {
    QStringList parts;
    if (task.pinnedAt.isValid()) parts << QStringLiteral("置顶");
    if (date < today)
        parts << QStringLiteral("已过期 %1 天").arg(date.daysTo(today));
    else if (task.dueAt.isValid())
        parts << toAppTime(task.dueAt).toString(QStringLiteral("HH:mm"));
    else if (!task.allDayDate.isValid() && task.startAt.isValid())
        parts << toAppTime(task.startAt).toString(QStringLiteral("HH:mm 开始"));
    return parts.join(QStringLiteral("  "));
}
}  // namespace

TodayWidget::TodayWidget(TaskStore* store, QWidget* parent)
    : QWidget(parent, Qt::Window), m_store(store) {
    // 保留系统标题栏与缩放边框。普通 close() 只隐藏这个窗口，不退出托盘进程。
    setAttribute(Qt::WA_QuitOnClose, false);
    setAttribute(Qt::WA_StyledBackground);
    setObjectName(QStringLiteral("TodayWidget"));
    setWindowTitle(QStringLiteral("今日任务 · %1").arg(Branding::displayName()));
    setMinimumSize(260, 180);
    resize(340, 360);
    setFont(ds::qfont(ds::FontScene::Body));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 8);
    layout->setSpacing(8);
    auto* header = new QHBoxLayout;
    m_date = new QLabel(this);
    m_date->setFont(ds::qfont(ds::FontScene::DetailTitle));
    header->addWidget(m_date, 1);
    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("TodayCount"));
    m_count->setFont(ds::qfont(ds::FontScene::Menu));
    header->addWidget(m_count);
    layout->addLayout(header);

    auto* input = new QHBoxLayout;
    m_quickAdd = new QLineEdit(this);
    m_quickAdd->setObjectName(QStringLiteral("TodayQuickAdd"));
    m_quickAdd->setPlaceholderText(QStringLiteral("添加今日任务"));
    m_quickAdd->setAccessibleName(m_quickAdd->placeholderText());
    m_quickAdd->setMaxLength(500);
    input->addWidget(m_quickAdd, 1);
    auto* add = new QPushButton(QStringLiteral("添加"), this);
    add->setObjectName(QStringLiteral("TodayAdd"));
    add->setProperty("primary", true);
    add->setEnabled(false);
    input->addWidget(add);
    layout->addLayout(input);
    m_error = new QLabel(this);
    m_error->setObjectName(QStringLiteral("TodayError"));
    m_error->setTextFormat(Qt::PlainText);
    m_error->setWordWrap(true);
    m_error->hide();
    layout->addWidget(m_error);
    connect(m_quickAdd, &QLineEdit::textChanged, add, [add](const QString& title) {
        add->setEnabled(!title.trimmed().isEmpty());
    });
    connect(m_quickAdd, &QLineEdit::returnPressed, this, &TodayWidget::addTask);
    connect(add, &QPushButton::clicked, this, &TodayWidget::addTask);

    m_tasks = new QTreeWidget(this);
    m_tasks->setObjectName(QStringLiteral("TodayTasks"));
    m_tasks->setAccessibleName(QStringLiteral("今日及已过期任务"));
    m_tasks->setHeaderHidden(true);
    m_tasks->setColumnCount(2);
    m_tasks->setRootIsDecorated(false);
    m_tasks->setUniformRowHeights(true);
    m_tasks->setExpandsOnDoubleClick(false);
    m_tasks->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tasks->header()->setStretchLastSection(false);
    m_tasks->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tasks->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    layout->addWidget(m_tasks, 1);
    m_empty = new QLabel(QStringLiteral("今天没有待办任务"), this);
    m_empty->setObjectName(QStringLiteral("TodayEmpty"));
    m_empty->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_empty, 1);
    connect(m_tasks, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (column == 0 && item->checkState(0) == Qt::Checked)
            completeTask(item->data(0, Qt::UserRole).toString());
    });
    connect(m_tasks, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        emit taskOpenRequested(item->data(0, Qt::UserRole).toString());
    });

    // 一次提交可能同时通知多个任务与整表；不要在 itemChanged 栈内删除当前行。
    m_refreshTimer.setSingleShot(true);
    connect(&m_refreshTimer, &QTimer::timeout, this, &TodayWidget::refresh);
    connect(store, &TaskStore::taskChanged, this, &TodayWidget::scheduleRefresh);
    connect(store, &TaskStore::tasksReset, this, &TodayWidget::scheduleRefresh);
    connect(store, &TaskStore::groupsChanged, this, &TodayWidget::scheduleRefresh);
    connect(store, &QObject::destroyed, this, &QWidget::hide);
    m_dayTimer.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_dayTimer, &QTimer::timeout, this, [this]() {
        if (m_today != toAppTime(appNow()).date()) scheduleRefresh();
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &TodayWidget::applyTheme);
    applyTheme();
}

void TodayWidget::applyTheme() {
    using C = ds::ColorToken;
    const auto color = [](C token) { return ThemeManager::instance().color(token).name(); };
    setStyleSheet(QStringLiteral(
        "QWidget#TodayWidget, QTreeWidget#TodayTasks{background:%1;border:0;}"
        "QLabel#TodayCount, QLabel#TodayEmpty{color:%2;}"
        "QLabel#TodayError{color:%3;}"
        "QTreeWidget#TodayTasks::item{padding:7px 0;}"
        "QTreeWidget#TodayTasks::item:hover{background:%4;}"
        "QTreeWidget#TodayTasks::item:selected{background:%5;color:%6;}")
        .arg(color(C::Surface), color(C::TextSecondary), color(C::Danger),
             color(C::RowHover), color(C::Selection), color(C::Text)));
    scheduleRefresh();
}

void TodayWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refresh();
    m_dayTimer.start(60000);
}

void TodayWidget::hideEvent(QHideEvent* event) {
    m_dayTimer.stop();
    m_refreshTimer.stop();
    QWidget::hideEvent(event);
}

void TodayWidget::scheduleRefresh() {
    if (isVisible() && !m_refreshTimer.isActive()) m_refreshTimer.start(0);
}

void TodayWidget::refresh() {
    if (!m_store) return;
    m_today = toAppTime(appNow()).date();
    m_date->setText(QLocale(QLocale::Chinese, QLocale::China).toString(m_today, QStringLiteral("M月d日 ddd")));
    const auto sections = buildSections(m_store->entities(), todayView(), m_today, m_store->archivedListIds());
    const QSignalBlocker blocker(m_tasks);
    const int scroll = m_tasks->verticalScrollBar()->value();
    const auto* current = m_tasks->currentItem();
    const QString currentId = current ? current->data(0, Qt::UserRole).toString() : QString();
    m_tasks->clear();
    const QFont timeFont = ds::qfont(ds::FontScene::MenuCaption);
    for (const ViewSection& section : sections) {
        for (const Entity& task : section.items) {
            const QDate date = effectiveDate(task);
            auto* item = new QTreeWidgetItem(QStringList{task.title, timeLabel(task, date, m_today)});
            item->setData(0, Qt::UserRole, task.id);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            item->setCheckState(0, Qt::Unchecked);
            item->setFont(1, timeFont);
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setForeground(1, ThemeManager::instance().color(
                date < m_today ? ds::ColorToken::Overdue : ds::ColorToken::TextSecondary));
            const QString tip = QStringLiteral("<qt>%1<br>%2<br>双击打开任务</qt>")
                .arg(task.title.toHtmlEscaped(), scheduleLabel(task).toHtmlEscaped());
            item->setToolTip(0, tip);
            item->setToolTip(1, tip);
            m_tasks->addTopLevelItem(item);
            if (task.id == currentId) m_tasks->setCurrentItem(item);
        }
    }
    const int count = m_tasks->topLevelItemCount();
    m_count->setText(QStringLiteral("%1 项待办").arg(count));
    m_tasks->setVisible(count > 0);
    m_empty->setVisible(count == 0);
    m_tasks->verticalScrollBar()->setValue(scroll);
}

void TodayWidget::addTask() {
    const QString title = m_quickAdd->text().trimmed();
    if (title.isEmpty() || !m_store) return;
    const QString id = m_store->createTask(title, m_store->inboxListId(), {}, {}, toAppTime(appNow()).date());
    if (id.isEmpty()) {
        m_error->setText(QStringLiteral("未能添加任务，请重试。"));
        m_error->show();
    } else {
        m_error->hide();
        m_quickAdd->clear();
    }
    m_quickAdd->setFocus();
}

void TodayWidget::completeTask(const QString& id) {
    if (!m_store) return;
    // 已收到外部修改但还没重绘时，不能把刚放弃、移期或归档的任务误标完成。
    if (!contains(m_store->entity(id), todayView(), toAppTime(appNow()).date(), m_store->archivedListIds())) {
        scheduleRefresh();
        return;
    }
    if (m_store->setCompleted(id, true)) {
        m_error->hide();
    } else {
        m_error->setText(QStringLiteral("未能标记完成，请重试。"));
        m_error->show();
        scheduleRefresh();
    }
}
}  // namespace kl
