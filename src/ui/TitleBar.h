#ifndef KYLINMEMO_TITLEBAR_H
#define KYLINMEMO_TITLEBAR_H

#include "../Common.h"

#include <QWidget>

class QToolButton;
class QMouseEvent;
class QEvent;

namespace kl {

// 无边框窗口拖动条；关闭仅取消桌面投影，不删除任务。
// 顶栏只显示三个小操作（纸色、置顶、关闭）：鼠标离开时隐藏但保留占位，
// 悬停、菜单使用、键盘焦点或有按键导航时出现。
class TitleBar : public QWidget {
    Q_OBJECT
public:
    explicit TitleBar(QWidget* parent = nullptr);

    void setColorIndicator(NoteColor color);
    void setPinned(bool pinned);
    bool isPinned() const { return m_pinned; }
    void setHovered(bool hovered);
    void setMenuOpen(bool open);
    void revealActions();
    bool actionsVisible() const { return m_actionsVisible; }

    QToolButton* colorButton() const { return m_colorButton; }
    QToolButton* pinButton() const { return m_pinButton; }
    QToolButton* closeButton() const { return m_closeButton; }

signals:
    void closeClicked();
    void colorClicked();
    void pinClicked();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refreshIcons();
    void applyActionsVisibility();
    bool shouldShowActions() const;

    QToolButton* m_colorButton = nullptr;
    QToolButton* m_pinButton = nullptr;
    QToolButton* m_closeButton = nullptr;
    NoteColor m_color = NoteColor::Yellow;
    bool m_pinned = false;
    bool m_hovered = false;
    bool m_menuOpen = false;
    bool m_focusWithin = false;
    bool m_keyboardReveal = false;
    bool m_actionsVisible = true;
    QPoint m_dragStartGlobal;
    QPoint m_dragStartWindowPos;
    bool m_dragging = false;
};

}  // namespace kl

#endif  // KYLINMEMO_TITLEBAR_H
