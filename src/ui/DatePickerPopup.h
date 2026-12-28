#ifndef KYLINLIST_DATEPICKERPOPUP_H
#define KYLINLIST_DATEPICKERPOPUP_H

#include "../domain/Entity.h"

#include <QColor>
#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QImage>
#include <QString>
#include <QVector>

class QCheckBox;
class QComboBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPaintEvent;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QTime;

namespace kl {

// 独立任务（便签底栏）日程表单的提交结果。所有 QDateTime 均为 UTC；
// 全天日期保持纯 QDate，不把午夜伪造成截止时刻。
struct NoteScheduleDraft {
    bool cleared = false;
    QDate allDayDate;
    QDate allDayEndDate;
    QDateTime startAt;
    QDateTime dueAt;
    QString recurrence = QStringLiteral("none");
    bool continuousReminder = false;
    QVector<TaskReminder> reminders;
};

// 明确时刻使用 UTC；纯日期使用 QDate，只有显示与输入时刻才换算应用时区。
// accepted() 使用 QDialog 已有信号，cleared() 表示用户明确点击了“清除”。
// 给定接口中信号与 const getter 同名；在非 const 对象上查询状态需通过 const 引用调用 getter。
class DatePickerPopup : public QDialog {
    Q_OBJECT
public:
    enum class Mode { Legacy, Schedule };

    explicit DatePickerPopup(QWidget* parent = nullptr, Mode mode = Mode::Legacy);

    Mode mode() const { return m_scheduleMode ? Mode::Schedule : Mode::Legacy; }
    bool scheduleMode() const { return m_scheduleMode; }

    // setDateTime 始终表示明确时刻，包含 00:00；与 setAllDayDate 互斥。
    void setDateTime(const QDateTime& dt);
    void setAllDayDate(const QDate& date);
    void setHasDate(bool has);
    void setReminder(const QDateTime& reminder);
    void setRecurrence(const QString& rule);
    void setPersistentReminder(bool enabled);
    void setContinuousReminder(bool enabled) { setPersistentReminder(enabled); }
    bool persistentReminder() const;
    bool continuousReminder() const { return persistentReminder(); }

    QDateTime dateTime() const;
    QDate allDayDate() const;
    bool hasDate() const;
    bool hasTime() const;
    QDateTime reminder() const;
    QString recurrence() const;
    bool cleared() const;

    // 独立任务日程模式：从实体加载草稿、校验并生成用于原子 saveTask 的字段集。
    void loadSchedule(const Entity& entity);
    bool buildScheduleDraft(NoteScheduleDraft* draft, QString* error = nullptr) const;
    void setScheduleMessage(const QString& message);
    void clearScheduleMessage();
    QString scheduleMessage() const { return m_scheduleMessageText; }
    void setClearedFlag(bool cleared);

    bool schedulePeriodMode() const { return m_periodMode; }
    bool scheduleAllDayMode() const { return m_periodAllDay; }
    QDate scheduleStartDate() const;
    QDate scheduleEndDate() const;
    QDateTime scheduleAnchor() const;
    QString scheduleRecurrence() const { return m_recurrence; }
    bool scheduleContinuousReminder() const { return m_persistentReminder; }
    QVector<int> scheduleReminderOffsets() const;

    // 供测试与调用方直接设置日程草稿；UI 交互也走同一状态。
    void setScheduleSingleAllDay(const QDate& date);
    void setScheduleSingleDateTime(const QDateTime& dueAt);
    void setScheduleAllDayRange(const QDate& start, const QDate& end);
    void setScheduleTimedRange(const QDateTime& startAt, const QDateTime& dueAt);
    void setScheduleModePeriod(bool period);
    void setScheduleAllDayMode(bool allDay);
    void setScheduleReminderOffsets(const QVector<int>& offsets);

    static QDate quickDate(int index, const QDate& today);

    void popupBelow(QWidget* anchor);
    void popupAt(const QRect& globalAnchor);

signals:
    void cleared();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    struct ScheduleReminderRow {
        QString id;
        int offsetMinutes = 0;
        QDateTime triggerAt;
        bool delivered = false;
        TaskReminder original;
        bool hasOriginal = false;
    };

    struct ScheduleAnchorInfo {
        bool valid = false;
        bool allDay = false;
        QDateTime utc;
        QDate date;
    };

    void buildUi();
    QWidget* buildMainPage(QWidget* parent);
    QWidget* buildScheduleMainPage(QWidget* parent);
    QWidget* buildTimePage(QWidget* parent);
    QWidget* buildReminderPage(QWidget* parent);
    QWidget* buildScheduleReminderPage(QWidget* parent);
    QWidget* buildRecurrencePage(QWidget* parent);
    void buildCalendarGrid();
    void refreshWeekdayLabels();
    void updateMonthLabel();
    void selectDate(const QDate& date);
    void applyTheme();
    void setRangeMode(bool range);
    void showMainPage();
    void openTimePage();
    void openReminderPage();
    void openRecurrencePage();
    void applyTime(const QTime& time);
    bool applyCustomTime();
    bool applyReminder();
    bool applyCustomRecurrence();
    QDate selectedDate() const;

    // 独立任务日程模式的界面同步与提醒草稿操作。
    void syncScheduleUi();
    void rebuildScheduleReminderPresets();
    void syncScheduleReminderPresetChecks();
    void refreshScheduleReminderUi();
    void updateScheduleReminderPreview();
    bool toggleScheduleReminderOffset(int offsetMinutes);
    bool addScheduleCustomReminder();
    void removeSelectedScheduleReminder();
    void cancelScheduleReminder();
    void commitScheduleReminder();
    void cancelScheduleRecurrence();
    ScheduleAnchorInfo scheduleAnchorInfo() const;
    bool parseScheduleClock(const QString& text, QTime* time) const;
    void ensureScheduleShadow();
    QRect scheduleCardRect() const;
    void updateSchedulePopupHeight();
    int schedulePreferredCardHeight(int pageIndex) const;
    int scheduleClampedCardHeight(int desiredHeight) const;
    QRect scheduleAvailableArea() const;
    void positionScheduleWindow(int cardHeight);

    QDateTime m_dateTime;
    QDate m_allDayDate;
    QDateTime m_reminder;
    QString m_recurrence = QStringLiteral("none");
    QDate m_visibleMonth;
    int m_firstDay = Qt::Monday;
    bool m_cleared = false;
    bool m_persistentReminder = false;

    bool m_scheduleMode = false;
    bool m_scheduleSyncing = false;
    bool m_periodMode = false;
    bool m_periodAllDay = false;
    QDate m_rangeStartDate;
    QDate m_rangeEndDate;
    QString m_rangeStartClock = QStringLiteral("00:00");
    QString m_rangeEndClock = QStringLiteral("01:00");
    int m_activeDateTarget = 0;
    bool m_rangeTimesTouched = false;
    bool m_loadedStartOnly = false;
    QDateTime m_loadedStartAt;
    QVector<ScheduleReminderRow> m_scheduleReminders;
    QVector<ScheduleReminderRow> m_reminderSnapshot;
    bool m_reminderSnapshotValid = false;
    bool m_continuousSnapshot = false;
    QString m_recurrenceSnapshot;
    bool m_recurrenceSnapshotValid = false;
    QDateTime m_timeSnapshotDateTime;
    QDate m_timeSnapshotAllDay;
    bool m_timeSnapshotValid = false;
    QDateTime m_baseAnchorUtc;
    bool m_baseAnchorValid = false;
    QString m_scheduleMessageText;
    int m_customRecurrenceRow = 5;

    QWidget* m_card = nullptr;
    QStackedWidget* m_pages = nullptr;
    QStackedWidget* m_modeStack = nullptr;
    QLabel* m_monthLabel = nullptr;
    QPushButton* m_dateButton = nullptr;
    QPushButton* m_rangeButton = nullptr;
    QPushButton* m_okButton = nullptr;
    QVector<QToolButton*> m_quickButtons;
    QVector<QLabel*> m_weekdayLabels;
    QVector<QToolButton*> m_dayButtons;

    QListWidget* m_timeList = nullptr;
    QLineEdit* m_timeEdit = nullptr;
    QListWidget* m_reminderList = nullptr;
    QLineEdit* m_customReminderEdit = nullptr;
    QCheckBox* m_persistentCheck = nullptr;
    QListWidget* m_recurrenceList = nullptr;
    QLineEdit* m_customRecurrenceEdit = nullptr;

    QLabel* m_scheduleMessageLabel = nullptr;
    QPushButton* m_timeEntryButton = nullptr;
    QWidget* m_scheduleRangePanel = nullptr;
    QPushButton* m_rangeStartDateButton = nullptr;
    QPushButton* m_rangeEndDateButton = nullptr;
    QLineEdit* m_rangeStartTimeEdit = nullptr;
    QLineEdit* m_rangeEndTimeEdit = nullptr;
    QCheckBox* m_rangeAllDayCheck = nullptr;

    QWidget* m_scheduleReminderPresetHost = nullptr;
    QGridLayout* m_scheduleReminderPresetLayout = nullptr;
    QVector<QPushButton*> m_scheduleReminderPresetButtons;
    QLabel* m_scheduleReminderHint = nullptr;
    QLabel* m_scheduleReminderSummary = nullptr;
    QPushButton* m_scheduleReminderCustomButton = nullptr;
    QWidget* m_scheduleReminderCustomForm = nullptr;
    QSpinBox* m_scheduleReminderAmount = nullptr;
    QComboBox* m_scheduleReminderUnit = nullptr;
    QPushButton* m_scheduleReminderAdd = nullptr;
    QPushButton* m_scheduleReminderCustomCancel = nullptr;
    QLabel* m_scheduleReminderPreview = nullptr;
    QListWidget* m_scheduleReminderList = nullptr;
    QPushButton* m_scheduleReminderRemove = nullptr;
    QPushButton* m_scheduleRecurrenceApply = nullptr;

    QImage m_scheduleShadow;
    QColor m_scheduleShadowColor;
    QRect m_scheduleShadowCardRect;
    QRect m_scheduleAnchorRect;
    bool m_scheduleAnchorValid = false;
    bool m_scheduleAboveAnchor = false;
};

} // namespace kl

#endif // KYLINLIST_DATEPICKERPOPUP_H
