#ifndef KYLINMEMO_MARKDOWNEDITOR_H
#define KYLINMEMO_MARKDOWNEDITOR_H

#include <QPointer>
#include <QStringList>
#include <QVector>
#include <QWidget>
#include "AppIcons.h"
#include "../domain/Entity.h"
class QKeyEvent;
class QMenu;
class QTimer;
class QScrollBar;
class QTextCursor;
class QTextEdit;
class QStackedWidget;
class QTabBar;
class QFrame;
class QHideEvent;
class QToolButton;
namespace kl {
class DocumentPreview;
class PopupMenu;
class TaskStore;
class MarkdownEditor : public QWidget {
    Q_OBJECT
public:
    // 单一格式动作枚举：供悬浮格式面板、选中文字气泡条复用；Count 为哨兵值。
    // 新动作只能追加在 ClearFormat 之后，保持既有 0..13 序号与 format0..8 按钮对应关系不变。
    enum class FormatAction { Bold, Italic, Strike, Heading, List, OrderedList, Quote, Code, Checklist, Link, EntityReference,
                              Underline, Highlight, ClearFormat, Paragraph, Heading1, Heading2, Heading3, Count };
    explicit MarkdownEditor(QWidget* parent = nullptr);
    void setStore(TaskStore* store);
    void setContent(const QString& content);
    QString content() const;
    // Rendered body text with formatting markers removed; whitespace is not trimmed.
    QString plainTextContent() const;
    QTextEdit* textEditor() const { return m_editor; }
    DocumentPreview* preview() const { return m_preview; }
    void setPreview(bool preview);
    void setCompact(bool compact);
    bool isCompact() const { return m_compact; }
    // Opt-in for an outer QScrollArea: grow to document height and use no inner scrollbars.
    // Listen to contentHeightChanged(int) when the surrounding layout needs notification.
    // false restores the desktop NoteWidget's ordinary expanding, scrollable editor.
    void setFlowLayout(bool enabled);
    bool flowLayout() const { return m_flowLayout; }
    int contentHeight() const { return m_contentHeight; }
    void setHighlightColor(const QString& color);
    QString highlightColor() const { return m_highlightColor; }
    void applyHighlight(const QString& color);
    bool insertEntityReference(const QString& entityId);
    void applyFormat(FormatAction action);
    QString formatLabel(FormatAction action) const;
    IconId formatIcon(FormatAction action) const;
    QString formatShortcut(FormatAction action) const;
    QVector<FormatAction> primaryFormats() const;
    QVector<FormatAction> allFormats() const;
    // 逐行快捷加号：在悬停或光标所在的视觉行（含软换行）左侧显示小加号，点击行左侧加号唤出块菜单。
    // 默认开启；宿主专属菜单项（附件/子任务/标签）仅在对应信号有接收者时显示。
    void setLinePlusEnabled(bool enabled);
    bool linePlusEnabled() const { return m_linePlusEnabled; }
    QToolButton* linePlusButton() const { return m_linePlusButton; }
    QMenu* lineMenu() const;
    // 钉住指定源码块（blockNumber，等价于源码行号）打开菜单；只读、禁用、预览或未显示时返回 false 且不写入。
    bool openLineMenu(int blockNumber);
    int linePlusBlockNumber() const { return m_linePlusBlock; }
signals:
    void contentChanged();
    void internalLinkActivated(QString entityId);
    void selectionChanged(bool hasSelection);
    void contentHeightChanged(int height);
    void highlightColorChanged(QString color);
    void checklistRequested();
    void attachmentRequested();
    void subtaskRequested();
    void tagRequested();
    void expandRequested();
protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;
private:
    void updateContentHeight();
    void clearFormatting();
    void applyInline(const QString& before, const QString& after, int formatKind);
    void applyBlock(const QString& prefix, int kind);
    void refreshPreview();
    void insertLink();
    void chooseEntityReference();
    void renderDocument();
    void renderLine(int line, bool source);
    void updateLineStates();
    void revealLines(int first, int last);
    void revealSelection();
    void synchronizeSource();
    bool linePlusEventFilter(QObject* watched, QEvent* event);
    void setupLinePlus();
    void updateLinePlusStyle();
    bool canShowLinePlus() const;
    void ensureLinePlusParent();
    void watchLinePlusAncestors();
    bool lineMenuCardGlobalPos(QPoint* result) const;
    void updateLinePlus();
    void scheduleLinePlusUpdate();
    void scheduleLinePlusHide();
    bool onLinePlusHideTimeout();
    bool visualLineAtPosition(const QPoint& viewportPos, int* blockNumber, int* visualIndex) const;
    int visualLineForCursor(const QTextCursor& cursor) const;
    QRect visualLineRectInViewport(int blockNumber, int visualIndex) const;
    void onLinePlusClicked();
    void repositionLineMenu();
    void scheduleLineMenuReposition();
    void populateLineMenu(int blockNumber);
    void onLineMenuAboutToHide();
    void executeLineMenuCommand(int command);
    void applyPinnedBlockFormat(FormatAction action);
    void applyDividerAtBlock(int blockNumber);
    bool handleLineMenuKey(QKeyEvent* key);
    QTextEdit* m_editor = nullptr;
    DocumentPreview* m_preview = nullptr;
    QStackedWidget* m_stack = nullptr;
    QTabBar* m_tabs = nullptr;
    QFrame* m_toolbar = nullptr;
    QWidget* m_actionHost = nullptr;
    QToolButton* m_referenceButton = nullptr;
    QPointer<TaskStore> m_store;
    QStringList m_sourceLines;
    QString m_highlightColor = QStringLiteral("yellow");
    int m_editingLine = -1;
    int m_contentHeight = 0;
    int m_scrollMinimumHeight = 0;
    int m_scrollMaximumHeight = QWIDGETSIZE_MAX;
    qreal m_scrollDocumentMargin = 0;
    QMargins m_scrollContentsMargins;
    QSizePolicy m_scrollSizePolicy;
    bool m_flowLayout = false;
    bool m_sizing = false;
    bool m_loading = false;
    bool m_rendering = false;
    bool m_lineUpdatePending = false;
    // 逐行加号与行菜单状态（追加在末尾以保持既有成员偏移不变）。
    QToolButton* m_linePlusButton = nullptr;
    PopupMenu* m_lineMenu = nullptr;
    QTimer* m_linePlusHideTimer = nullptr;
    QTimer* m_linePlusUpdateTimer = nullptr;
    QWidget* m_linePlusParent = nullptr;
    QVector<QPointer<QWidget>> m_linePlusWatchedWidgets;
    QVector<QPointer<QScrollBar>> m_linePlusWatchedBars;
    int m_linePlusBlock = -1;
    int m_linePlusVisualLine = 0;
    int m_hoverBlock = -1;
    int m_hoverVisualLine = 0;
    int m_menuBlock = -1;
    int m_menuVisualLine = 0;
    int m_linePlusGutter = 0;
    bool m_compact = false;
    bool m_linePlusEnabled = true;
    bool m_viewportHover = false;
    bool m_plusHover = false;
    bool m_lineMenuTriggered = false;
    bool m_lineMenuHadEditorFocus = false;
    bool m_lineMenuFilterInstalled = false;
    bool m_openingLineMenu = false;
};
}  // namespace kl

#endif // KYLINMEMO_MARKDOWNEDITOR_H
