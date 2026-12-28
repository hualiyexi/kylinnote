#pragma once

#include <QColor>
#include <QDate>
#include <QDateTime>
#include <QIcon>
#include <QImage>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QWidget>

class QAction;
class QCloseEvent;
class QEvent;
class QHideEvent;
class QLabel;
class QLineEdit;
class QMouseEvent;
class QMoveEvent;
class QPaintEvent;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace kl {
class DatePickerPopup;
class PopupMenu;
class ResizeGrip;
class TaskStore;

class TodayWidget final : public QWidget {
    Q_OBJECT
public:
    explicit TodayWidget(TaskStore* store, QWidget* parent = nullptr);
    ~TodayWidget() override;

    // App 负责持久化、fitGeometry 与显隐；这里只应用并校验状态。
    // scopeKey 非法（或对应清单已归档/不存在）时回退到收集箱；不触发 presentationChanged。
    void restorePresentation(const QString& scopeKey, const QRect& geometry, bool showCompleted);
    QString scopeKey() const;
    bool showCompleted() const;
    // 托盘召回等显式打开时临时浮起；失活后按便签惯例回到桌面底层。
    void raiseTemporarily();

signals:
    void taskOpenRequested(QString id);
    // 范围、显示已完成或几何发生变化；App 合并保存。
    void presentationChanged();
    // 仅显式 closeEvent 成功时发出；hide 不发。
    void closed();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    struct QuickDateDraft {
        bool touched = false;
        bool cleared = false;
        bool hasTime = false;
        QDate allDayDate;
        QDateTime dueAt;
        QDateTime reminder;
        QString recurrence = QStringLiteral("none");
        bool continuous = false;
    };

    void buildUi();
    void buildMenus();
    void applyTheme();
    void updateShadow();
    void updateHeader();
    void updateQuickDateUi();
    void updateQuickFocus();
    void scheduleRefresh();
    void refresh();
    void addTask();
    void setTaskChecked(const QString& id, bool checked);
    void openQuickDatePicker();
    void showScopeMenu();
    void showMoreMenu();
    bool requestScopeChange(const QString& key);
    void setScopeInternal(const QString& canonical, bool notify);
    QString canonicalScopeKey(const QString& requested) const;
    QString scopeLabel(const QString& key) const;
    QIcon scopeIcon(const QString& key, int size) const;
    QString defaultListId() const;
    QDate defaultScopeDate() const;
    bool hasDraft() const;
    void showMessage(const QString& text, bool hint);
    void clearMessage();
    void handleGeometryChanged();
    void repositionGrip();
    void beginWindowDrag(QMouseEvent* event);
    void continueWindowDrag(QMouseEvent* event);
    void endWindowDrag();
    void applyWindowFlags(bool raised);
    void scheduleBottomCheck();
    bool popupOpen() const;

    QPointer<TaskStore> m_store;
    QWidget* m_card = nullptr;
    QWidget* m_header = nullptr;
    QToolButton* m_scopeButton = nullptr;
    QToolButton* m_moreButton = nullptr;
    QWidget* m_quickRow = nullptr;
    QLabel* m_quickIcon = nullptr;
    QLineEdit* m_quickAdd = nullptr;
    QToolButton* m_dateButton = nullptr;
    QPushButton* m_addButton = nullptr;
    QLabel* m_message = nullptr;
    QTreeWidget* m_tasks = nullptr;
    QLabel* m_empty = nullptr;
    ResizeGrip* m_grip = nullptr;
    PopupMenu* m_scopeMenu = nullptr;
    PopupMenu* m_moreMenu = nullptr;
    QAction* m_showCompletedAction = nullptr;
    QPointer<DatePickerPopup> m_datePicker;

    QString m_scopeKey = QStringLiteral("today");
    bool m_showCompleted = false;
    QuickDateDraft m_dateDraft;
    QSet<QString> m_collapsedSections;

    QDate m_today;
    QTimer m_refreshTimer;
    QTimer m_dayTimer;
    QMetaObject::Connection m_quickFocusConnection;
    QImage m_shadow;
    QColor m_shadowColor;
    QRect m_lastGeometry;
    bool m_ready = false;
    bool m_restoring = false;
    bool m_messageIsHint = false;
    bool m_draggingWindow = false;
    bool m_temporaryRaised = false;
    bool m_applyingFlags = false;
    QString m_checkPressId;
    QPoint m_dragPressGlobal;
    QPoint m_dragStartPos;
};

}  // namespace kl
