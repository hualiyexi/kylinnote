#include "ReminderScheduler.h"

#include "TaskStore.h"

#include <QAbstractEventDispatcher>
#include <QCoreApplication>
#include <QEvent>
#include <QScopedValueRollback>

namespace kl {
namespace { const int kPollIntervalMs = 15000; }

ReminderScheduler::ReminderScheduler(TaskStore *store, QObject *parent) : QObject(parent), m_store(store)
{
    m_timer.setInterval(kPollIntervalMs); m_timer.setTimerType(Qt::CoarseTimer);
    connect(&m_timer, &QTimer::timeout, this, [this]() { checkDue(); });
}
void ReminderScheduler::start()
{
    if (m_running) return; m_running = true;
    if (QCoreApplication::instance()) QCoreApplication::instance()->installEventFilter(this);
    QAbstractEventDispatcher *dispatcher = QAbstractEventDispatcher::instance(thread());
    if (dispatcher) m_awakeConnection = connect(dispatcher, &QAbstractEventDispatcher::awake, this, &ReminderScheduler::checkAfterWake);
    m_timer.start(); checkDue();
}
void ReminderScheduler::stop()
{
    m_running = false; m_timer.stop();
    if (QCoreApplication::instance()) QCoreApplication::instance()->removeEventFilter(this);
    disconnect(m_awakeConnection); m_awakeConnection = QMetaObject::Connection();
}
void ReminderScheduler::reset()
{
    stop(); m_lastCheck = QDateTime(); m_elapsed.invalidate(); m_checking = false;
}
void ReminderScheduler::checkAfterWake()
{
    if (!m_running || m_checking) return;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const qint64 wallElapsed = m_lastCheck.isValid() ? m_lastCheck.msecsTo(now) : kPollIntervalMs;
    if (!m_elapsed.isValid() || m_elapsed.elapsed() >= kPollIntervalMs || wallElapsed >= kPollIntervalMs || wallElapsed < 0) checkDue(now);
}
bool ReminderScheduler::eventFilter(QObject *watched, QEvent *event)
{
    if (m_running && (event->type() == QEvent::ApplicationActivate || event->type() == QEvent::ApplicationStateChange)) checkDue();
    return QObject::eventFilter(watched, event);
}
void ReminderScheduler::checkDue(const QDateTime &now)
{
    if (!m_store || m_checking || !now.isValid()) return;
    QScopedValueRollback<bool> guard(m_checking, true);
    const QDateTime utc = now.toUTC(); m_lastCheck = utc; m_elapsed.restart();
    const QVector<Entity> tasks = m_store->entities();
    const QSet<QString> archived = m_store->archivedListIds();
    for (const Entity &task : tasks) {
        if (!m_store) break;
        if (task.kind != EntityKind::Task || task.status != TaskStatus::Active || task.deleted) continue;
        if (archived.contains(task.listId)) continue;   // 归档清单：初查即排除
        const bool continuous = task.continuousReminder;
        for (const TaskReminder &reminder : task.reminders) {
            if (!m_store) break;
            if (!reminder.triggerAt.isValid() || reminder.triggerAt > utc) continue;
            const bool alreadyDelivered = m_store->isReminderDelivered(reminder.id);
            if (!continuous) {
                // 普通单次提醒：沿用原 claim 与关闭语义，迟到一次也只投递一次。
                if (alreadyDelivered) continue;
                if (!m_store->markReminderDelivered(reminder.id, reminder.triggerAt, utc)) continue;
            } else {
                // 持续提醒：首次沿用 claim；之后按本安装最近 deliveredAt 每 30 秒一次，
                // 窗口到 triggerAt+30 分钟。一次 checkDue 对同一提醒最多投递一次，
                // 睡眠后只补当前这一次，不按错过的 30 秒倍数爆发。
                if (utc > reminder.triggerAt.addSecs(30 * 60)) continue;
                if (!alreadyDelivered) {
                    if (!m_store->markReminderDelivered(reminder.id, reminder.triggerAt, utc)) continue;
                } else {
                    if (reminder.acknowledgedAt.isValid()) continue;
                    if (!reminder.deliveredAt.isValid()) continue;
                    if (utc < reminder.deliveredAt.addSecs(30)) continue;
                    if (!m_store->repeatReminderDelivered(reminder.id, reminder.deliveredAt, utc)) continue;
                }
            }
            if (!m_store) break;
            // claim/repeat 成功后复查：期间可能发生归档/删除/完成/确认。
            const Entity current = m_store->entity(task.id);
            bool stillCurrent = false;
            for (const TaskReminder &row : current.reminders)
                if (row.id == reminder.id && row.triggerAt == reminder.triggerAt) stillCurrent = true;
            if (current.id.isEmpty() || current.kind != EntityKind::Task || current.status != TaskStatus::Active
                || current.deleted || m_store->isListArchived(current.listId) || !stillCurrent) continue;
            emit reminderDue(task.id); emit reminderTriggered(task.id, reminder.id);
        }
    }
}
bool ReminderScheduler::snoozeReminder(const QString &reminderId, int minutes, const QDateTime &now)
{
    if (!m_store || minutes <= 0) return false;
    Entity value;
    for (const Entity &candidate : m_store->entities()) for (const TaskReminder &row : candidate.reminders)
        if (row.id == reminderId) value = candidate;
    if (value.id.isEmpty() || value.kind != EntityKind::Task || value.status != TaskStatus::Active || value.deleted
        || m_store->isListArchived(value.listId)) return false;
    const QDateTime base = now.isValid() ? now.toUTC() : QDateTime::currentDateTimeUtc();
    const QDateTime next = base.addSecs(qint64(minutes) * 60);
    if (!next.isValid() || next.date().year() > 9999) return false;
    bool found = false;
    for (TaskReminder &row : value.reminders) if (row.id == reminderId) { row.triggerAt = next; found = true; }
    // 修改 trigger 会在 prepareSave/Repository 中重置 deliveredAt 并删除旧投递行，
    // 从而为持续提醒开启新的 30 秒重复窗口。
    return found && m_store->saveTask(value);
}
bool ReminderScheduler::snooze(const QString &entityId, int minutes, const QDateTime &now)
{
    if (!m_store) return false; const Entity value = m_store->entity(entityId);
    if (value.id.isEmpty() || value.kind != EntityKind::Task || value.status != TaskStatus::Active || value.deleted
        || m_store->isListArchived(value.listId)) return false;
    const int primary = primaryReminderIndex(value);
    return primary >= 0 && snoozeReminder(value.reminders.at(primary).id, minutes, now);
}

} // namespace kl
