#ifndef KYLINLIST_NOTESCHEDULEPOPUP_H
#define KYLINLIST_NOTESCHEDULEPOPUP_H

#include "DatePickerPopup.h"

#include <QString>

class QWidget;

namespace kl {

class TaskStore;

// 独立任务（桌面便签底栏）日程编辑器：复用 DatePickerPopup 的独立任务模式，
// 确认时基于 TaskStore 当前快照与打开时 revision 做一次原子 saveTask；
// 取消、非法区间与编辑期间的外部修改均零写入。
class NoteSchedulePopup : public DatePickerPopup {
    Q_OBJECT
public:
    explicit NoteSchedulePopup(TaskStore* store, const QString& taskId, QWidget* parent = nullptr);

    bool isValid() const { return m_valid; }
    QString taskId() const { return m_taskId; }
    qint64 baseRevision() const { return m_baseRevision; }

public slots:
    void accept() override;

signals:
    void saved(QString taskId);
    void saveFailed(QString message);

private:
    bool performSave(bool clear);
    bool commitEntity(const Entity& updated);
    void showMessage(const QString& message);

    TaskStore* m_store = nullptr;
    QString m_taskId;
    qint64 m_baseRevision = 0;
    bool m_valid = false;
};

// 在 anchor 下方打开指定任务的日程编辑弹层。调用方负责先 flush 便签未落盘的编辑。
// 返回 true 表示弹层已成功打开（实际保存/失败由弹层确认时执行并发出信号）。
bool editNoteSchedule(QWidget* anchor, TaskStore* store, const QString& taskId);

} // namespace kl

#endif // KYLINLIST_NOTESCHEDULEPOPUP_H
