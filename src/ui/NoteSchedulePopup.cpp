#include "NoteSchedulePopup.h"

#include "../Common.h"
#include "../app/TaskStore.h"
#include "../domain/Entity.h"
#include "../domain/Recurrence.h"

#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QWidget>

namespace kl {
namespace {

bool sameInstant(const QDateTime& a, const QDateTime& b)
{
    if (a.isValid() != b.isValid()) return false;
    if (!a.isValid()) return true;
    return a.toUTC() == b.toUTC();
}

QString canonicalRuleKey(const QString& rule)
{
    recurrence::Rule parsed;
    if (!recurrence::parse(rule, &parsed)) return QString();
    return recurrence::canonical(parsed);
}

bool sameReminderRows(const QVector<TaskReminder>& current, const QVector<TaskReminder>& draft)
{
    if (current.size() != draft.size()) return false;
    for (int index = 0; index < current.size(); ++index) {
        const TaskReminder& left = current.at(index);
        const TaskReminder& right = draft.at(index);
        if (left.id != right.id) return false;
        if (!sameInstant(left.triggerAt, right.triggerAt)) return false;
    }
    return true;
}

} // namespace

NoteSchedulePopup::NoteSchedulePopup(TaskStore* store, const QString& taskId, QWidget* parent)
    : DatePickerPopup(parent, Mode::Schedule)
    , m_store(store)
    , m_taskId(taskId)
{
    setObjectName(QStringLiteral("NoteSchedulePopup"));
    setWindowTitle(QStringLiteral("日程与提醒"));
    setAccessibleName(QStringLiteral("日程与提醒"));
    if (!m_store || m_taskId.isEmpty()) return;
    const Entity task = m_store->entity(m_taskId);
    if (task.id.isEmpty() || task.kind != EntityKind::Task || task.deleted) return;
    const qint64 revision = m_store->entityRevisions().value(m_taskId, 0);
    if (revision <= 0) return;
    m_baseRevision = revision;
    m_valid = true;
    loadSchedule(task);
}

void NoteSchedulePopup::showMessage(const QString& message)
{
    setScheduleMessage(message);
}

void NoteSchedulePopup::accept()
{
    if (!m_valid) {
        QDialog::reject();
        return;
    }
    const bool clearRequested = static_cast<const DatePickerPopup&>(*this).cleared();
    if (!performSave(clearRequested)) {
        if (clearRequested) setClearedFlag(false);
        return;
    }
    QDialog::accept();
}

bool NoteSchedulePopup::commitEntity(const Entity& updated)
{
    if (!m_store || !m_store->saveTask(updated)) {
        QString message = m_store ? m_store->lastError().trimmed() : QString();
        if (message.isEmpty()) message = QStringLiteral("日程保存失败，请重试。");
        showMessage(message);
        emit saveFailed(message);
        return false;
    }
    m_baseRevision = m_store->entityRevisions().value(m_taskId, m_baseRevision + 1);
    emit saved(m_taskId);
    return true;
}

bool NoteSchedulePopup::performSave(bool clear)
{
    if (!m_valid || !m_store) return false;
    Entity latest = m_store->entity(m_taskId);
    if (latest.id.isEmpty() || latest.kind != EntityKind::Task || latest.deleted) {
        const QString message = QStringLiteral("任务不存在或已删除。");
        showMessage(message);
        emit saveFailed(message);
        return false;
    }
    const qint64 currentRevision = m_store->entityRevisions().value(m_taskId, 0);
    if (m_baseRevision <= 0 || currentRevision != m_baseRevision) {
        const QString message = QStringLiteral("任务已在别处更改，请重新打开日期设置。");
        showMessage(message);
        emit saveFailed(message);
        return false;
    }

    if (clear) {
        const bool alreadyCleared = !latest.allDayDate.isValid() && !latest.allDayEndDate.isValid()
            && !latest.startAt.isValid() && !latest.dueAt.isValid()
            && canonicalRuleKey(latest.recurrence).isEmpty()
            && !latest.continuousReminder && latest.reminders.isEmpty();
        if (alreadyCleared) return true;
        Entity updated = latest;
        updated.allDayDate = QDate();
        updated.allDayEndDate = QDate();
        updated.startAt = QDateTime();
        updated.dueAt = QDateTime();
        updated.recurrence = QStringLiteral("none");
        updated.continuousReminder = false;
        updated.reminders.clear();
        return commitEntity(updated);
    }

    NoteScheduleDraft draft;
    QString error;
    if (!buildScheduleDraft(&draft, &error)) {
        if (error.isEmpty()) error = QStringLiteral("日程设置无效，请检查后重试。");
        showMessage(error);
        emit saveFailed(error);
        return false;
    }
    if (draft.cleared) {
        const bool alreadyCleared = !latest.allDayDate.isValid() && !latest.allDayEndDate.isValid()
            && !latest.startAt.isValid() && !latest.dueAt.isValid()
            && canonicalRuleKey(latest.recurrence).isEmpty()
            && !latest.continuousReminder && latest.reminders.isEmpty();
        if (alreadyCleared) return true;
        Entity updated = latest;
        updated.allDayDate = QDate();
        updated.allDayEndDate = QDate();
        updated.startAt = QDateTime();
        updated.dueAt = QDateTime();
        updated.recurrence = QStringLiteral("none");
        updated.continuousReminder = false;
        updated.reminders.clear();
        return commitEntity(updated);
    }

    Entity updated = latest;
    bool changed = false;
    if (updated.allDayDate != draft.allDayDate) {
        updated.allDayDate = draft.allDayDate;
        changed = true;
    }
    if (updated.allDayEndDate != draft.allDayEndDate) {
        updated.allDayEndDate = draft.allDayEndDate;
        changed = true;
    }
    if (!sameInstant(updated.startAt, draft.startAt)) {
        updated.startAt = draft.startAt;
        changed = true;
    }
    if (!sameInstant(updated.dueAt, draft.dueAt)) {
        updated.dueAt = draft.dueAt;
        changed = true;
    }
    if (canonicalRuleKey(updated.recurrence) != canonicalRuleKey(draft.recurrence)) {
        updated.recurrence = draft.recurrence;
        changed = true;
    }
    if (updated.continuousReminder != draft.continuousReminder) {
        updated.continuousReminder = draft.continuousReminder;
        changed = true;
    }
    if (!sameReminderRows(updated.reminders, draft.reminders)) {
        updated.reminders = draft.reminders;
        changed = true;
    }
    if (!changed) return true;
    return commitEntity(updated);
}

bool editNoteSchedule(QWidget* anchor, TaskStore* store, const QString& taskId)
{
    if (!anchor || !store || taskId.isEmpty()) return false;
    const Entity task = store->entity(taskId);
    if (task.id.isEmpty() || task.kind != EntityKind::Task || task.deleted) return false;
    QWidget* host = anchor->window();
    if (!host) host = anchor;
    const auto existing = host->findChildren<NoteSchedulePopup*>();
    for (NoteSchedulePopup* popup : existing) {
        if (popup && popup->isVisible()) popup->reject();
    }
    auto* popup = new NoteSchedulePopup(store, taskId, host);
    if (!popup->isValid()) {
        delete popup;
        return false;
    }
    QObject::connect(popup, &QDialog::finished, popup, &QObject::deleteLater);
    popup->popupBelow(anchor);
    return true;
}

} // namespace kl
