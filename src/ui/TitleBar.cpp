#include "TitleBar.h"
#include "AppIcons.h"
#include "ColorTheme.h"

#include <QApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>

namespace kl {
namespace {

QIcon colorDotIcon(NoteColor color) {
    const auto spec = ColorTheme::spec(color);
    const int size = 13;
    const qreal dpr = 2.0;
    QPixmap pixmap(qRound(size * dpr), qRound(size * dpr));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(spec.border), 1.0));
    painter.setBrush(QColor(spec.body));
    painter.drawEllipse(QRectF(1, 1, size - 2, size - 2));
    painter.end();
    return QIcon(pixmap);
}

}  // namespace

TitleBar::TitleBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("TitleBar"));
    setFixedHeight(TitleBarHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::ArrowCursor);
    setAttribute(Qt::WA_StyledBackground, true);

    QHBoxLayout* layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 1, 8, 1);
    layout->setSpacing(2);
    layout->addStretch(1);

    const auto makeButton = [this](const QString& objectName, const QString& toolTip,
                                   const QString& accessibleName) {
        auto* button = new QToolButton(this);
        button->setObjectName(objectName);
        button->setFixedSize(22, 22);
        button->setIconSize(QSize(13, 13));
        button->setToolTip(toolTip);
        button->setAccessibleName(accessibleName);
        button->setFocusPolicy(Qt::TabFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->installEventFilter(this);
        return button;
    };

    m_colorButton = makeButton(QStringLiteral("NotePaletteButton"),
                               QStringLiteral("便签颜色（十二色）"),
                               QStringLiteral("切换便签颜色"));
    layout->addWidget(m_colorButton);
    connect(m_colorButton, &QToolButton::clicked, this, &TitleBar::colorClicked);

    m_pinButton = makeButton(QStringLiteral("NotePinButton"),
                             QStringLiteral("置顶（保持在最前）"),
                             QStringLiteral("置顶（保持在最前）"));
    m_pinButton->setCheckable(true);
    layout->addWidget(m_pinButton);
    connect(m_pinButton, &QToolButton::clicked, this, &TitleBar::pinClicked);

    m_closeButton = makeButton(QStringLiteral("CloseButton"),
                               QStringLiteral("关闭便签（任务保留在面板中，不会删除）"),
                               QStringLiteral("关闭便签"));
    layout->addWidget(m_closeButton);
    connect(m_closeButton, &QToolButton::clicked, this, &TitleBar::closeClicked);

    setColorIndicator(NoteColor::Yellow);
    setPinned(false);
    m_hovered = false;
    m_actionsVisible = true;
    applyActionsVisibility();
}

void TitleBar::setHovered(bool hovered) {
    m_hovered = hovered;
    if (!hovered)
        m_keyboardReveal = false;
    refreshIcons();
    applyActionsVisibility();
    update();
}

void TitleBar::setMenuOpen(bool open) {
    m_menuOpen = open;
    applyActionsVisibility();
}

void TitleBar::revealActions() {
    m_keyboardReveal = true;
    refreshIcons();
    applyActionsVisibility();
}

bool TitleBar::shouldShowActions() const {
    return m_hovered || m_menuOpen || m_focusWithin || m_keyboardReveal;
}

void TitleBar::applyActionsVisibility() {
    const bool visible = shouldShowActions();
    if (m_actionsVisible == visible)
        return;
    m_actionsVisible = visible;
    for (QToolButton* button : {m_colorButton, m_pinButton, m_closeButton}) {
        if (button)
            button->setVisible(visible);
    }
}

void TitleBar::setColorIndicator(NoteColor color) {
    m_color = ColorTheme::fromInt(ColorTheme::toInt(color));
    refreshIcons();
}

void TitleBar::setPinned(bool pinned) {
    m_pinned = pinned;
    const QSignalBlocker blocker(m_pinButton);
    m_pinButton->setChecked(pinned);
    const QString label = pinned ? QStringLiteral("取消置顶")
                                 : QStringLiteral("置顶（保持在最前）");
    m_pinButton->setToolTip(label);
    m_pinButton->setAccessibleName(label);
    refreshIcons();
}

void TitleBar::refreshIcons() {
    if (!m_colorButton || !m_pinButton || !m_closeButton)
        return;
    const auto spec = ColorTheme::spec(m_color);
    const QColor ink(spec.text);
    const QColor muted(spec.barText);
    const QColor actionInk = m_hovered || m_keyboardReveal ? ink : muted;
    m_colorButton->setIcon(colorDotIcon(m_color));
    m_pinButton->setIcon(AppIcons::icon(AppIcons::iconName(IconId::Pin),
                                        m_pinned ? ink : actionInk, 13));
    m_closeButton->setIcon(AppIcons::icon(AppIcons::iconName(IconId::Close), actionInk, 13));
}

bool TitleBar::eventFilter(QObject* watched, QEvent* event) {
    const auto isAction = [this](QObject* object) {
        return object == m_colorButton || object == m_pinButton || object == m_closeButton;
    };
    if (isAction(watched)) {
        if (event->type() == QEvent::FocusIn) {
            m_focusWithin = true;
            m_keyboardReveal = true;
            refreshIcons();
            applyActionsVisibility();
        } else if (event->type() == QEvent::FocusOut) {
            QTimer::singleShot(0, this, [this]() {
                QWidget* focus = QApplication::focusWidget();
                const bool stillInside = focus &&
                    (focus == m_colorButton || focus == m_pinButton || focus == m_closeButton);
                if (m_focusWithin != stillInside) {
                    m_focusWithin = stillInside;
                    refreshIcons();
                    applyActionsVisibility();
                }
            });
        }
    }
    return QWidget::eventFilter(watched, event);
}

void TitleBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    QWidget* top = window();
    if (!top) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_dragging = true;
    m_dragStartGlobal = event->globalPos();
    m_dragStartWindowPos = top->frameGeometry().topLeft();
    event->accept();
}

void TitleBar::mouseMoveEvent(QMouseEvent* event) {
    if (!m_dragging) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    QWidget* top = window();
    if (!top) {
        return;
    }
    const QPoint offset = event->globalPos() - m_dragStartGlobal;
    top->move(m_dragStartWindowPos + offset);
    event->accept();
}

void TitleBar::mouseReleaseEvent(QMouseEvent* event) {
    if (m_dragging && event->button() == Qt::LeftButton) {
        m_dragging = false;
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

}  // namespace kl
