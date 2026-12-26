#pragma once

#include <QDate>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QTreeWidget;

namespace kl {
class TaskStore;

class TodayWidget final : public QWidget {
    Q_OBJECT
public:
    explicit TodayWidget(TaskStore* store, QWidget* parent = nullptr);

signals:
    void taskOpenRequested(QString id);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void applyTheme();
    void scheduleRefresh();
    void refresh();
    void addTask();
    void completeTask(const QString& id);

    QPointer<TaskStore> m_store;
    QLabel* m_date = nullptr;
    QLabel* m_count = nullptr;
    QLineEdit* m_quickAdd = nullptr;
    QLabel* m_error = nullptr;
    QTreeWidget* m_tasks = nullptr;
    QLabel* m_empty = nullptr;
    QDate m_today;
    QTimer m_refreshTimer;
    QTimer m_dayTimer;
};
}  // namespace kl
