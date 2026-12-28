#pragma once
#include <QPointer>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include "../domain/Entity.h"

class QAction;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;

namespace kl {
class AttachmentWidget;
class FormatPanel;
class MarkdownEditor;
class NoteChecklist;
class PopupMenu;
class ResizeGrip;
class SelectionBubble;
class TaskStore;
class TitleBar;
class ToastIsland;

class NoteWidget : public QWidget {
    Q_OBJECT
public:
    explicit NoteWidget(const Entity& task, QWidget* parent = nullptr);
    ~NoteWidget() override;

    QString id() const {
        return m_task.id;
    }
    int zOrder() const {
        return m_task.zOrder;
    }
    Entity snapshot() const;
    void applyTask(const Entity& task);
    void applySaved(const Entity& task);
    void applyDesktopSaved();
    void setSaveFailed(bool failed);
    void reportSaveError(const QString& message);
    void reportDesktopSaveError(const QString& message);
    void reportConflict();
    void clearSaveError();
    bool saveFailed() const {
        return m_saveFailed;
    }
    bool hasConflict() const {
        return m_conflict;
    }
    bool titleDirty() const {
        return m_titleDirty;
    }
    bool descriptionDirty() const {
        return m_bodyDirty;
    }
    bool conflictsWith(const Entity& current) const;
    QString draftTitle() const;
    QString draftBody() const;
    void setLayer(NoteLayer layer);
    NoteLayer layer() const {
        return m_task.layer;
    }
    NoteLayer layerBeforePin() const {
        return m_layerBeforePin;
    }
    bool isPinned() const {
        return m_task.layer == NoteLayer::OnTop;
    }
    void togglePin();
    NoteLayer cycleLayer();
    void setColor(NoteColor color);
    NoteColor color() const {
        return m_task.color;
    }
    void raiseTemporarily();
    void focusEditor();
    bool flush();
    bool retrySave();
    bool finishEditing();
    void reloadFromStore();
    void setExpanded(bool expanded);
    bool isExpanded() const {
        return m_expanded;
    }
    void setStore(TaskStore* store);
    void refreshAttachments();
    void openSchedule();
    QString scheduleSummary() const;

signals:
    void activated(NoteWidget* note);
    void closeRequested(NoteWidget* note);
    void saveRequested(NoteWidget* note);
    void desktopStateRequested(NoteWidget* note);
    void taskOpenRequested(QString id);
    void completionRequested(QString id, bool completed);
    void checklistToggled(QString id, int index, bool completed);
    void newNoteRequested();
    void trashRequested(QString id);

protected:
    void moveEvent(QMoveEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool focusNextPrevChild(bool next) override;

private:
    void buildUi();
    void buildMenus();
    void applyPresentation();
    void updateColorPresentation();
    void updateScheduleSummary();
    void updateScheduleElision();
    void updateStatusDisplay();
    void updateWindowTitle();
    void setStatusMessage(const QString& message, bool retryable);
    void applyWindowFlags();
    void scheduleSave();
    void scheduleDesktopSave();
    void beginTextSession();
    bool endTextSession();
    void maybeEndTextSession();
    void showColorMenu();
    bool handleColorMenuKey(QKeyEvent* event);
    void syncColorChecks();
    void updateColorFocusRing();
    void showMoreMenu();
    void showConflictMenu();
    void showFormatPanel();
    void toggleExpanded();
    void resolveConflictKeepLocal();
    void handleStatusClick();
    void requestCompletion(bool checked = true);
    void requestNewNote();
    void requestTrash();
    void showToast(const QString& text);
    void placeToast();
    void polish(QWidget* widget);

    Entity m_task;
    QString m_baseTitle;
    QString m_baseBody;
    QPointer<TaskStore> m_store;
    TitleBar* m_titleBar = nullptr;
    QWidget* m_header = nullptr;
    QLineEdit* m_titleEdit = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_schedule = nullptr;
    QToolButton* m_formatButton = nullptr;
    QToolButton* m_moreButton = nullptr;
    NoteChecklist* m_checklist = nullptr;
    AttachmentWidget* m_attachments = nullptr;
    MarkdownEditor* m_editor = nullptr;
    SelectionBubble* m_bubble = nullptr;
    FormatPanel* m_formatPanel = nullptr;
    ResizeGrip* m_grip = nullptr;
    ToastIsland* m_toast = nullptr;
    PopupMenu* m_colorMenu = nullptr;
    PopupMenu* m_moreMenu = nullptr;
    PopupMenu* m_conflictMenu = nullptr;
    QVector<QAction*> m_colorActions;
    QVector<QToolButton*> m_colorButtons;
    int m_colorFocusIndex = 0;
    QTimer m_saveTimer;
    QTimer m_desktopTimer;
    QTimer m_dayTimer;
    QString m_editSession;
    QString m_saveMessage;
    QString m_scheduleFullSummary;
    QString m_scheduleCompactSummary;
    NoteLayer m_layerBeforePin = NoteLayer::Normal;
    bool m_loading = false;
    bool m_ready = false;
    bool m_saveFailed = false;
    bool m_desktopFailed = false;
    bool m_conflict = false;
    bool m_titleDirty = false;
    bool m_bodyDirty = false;
    bool m_pending = false;
    bool m_desktopDirty = false;
    bool m_temporary = false;
    bool m_applyingFlags = false;
    bool m_expanded = false;
};
}  // namespace kl
