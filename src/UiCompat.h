#ifndef KYLINMEMO_UICDMPAT_H
#define KYLINMEMO_UICDMPAT_H

#include <QColor>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QPalette>
#include <QPoint>
#include <QScreen>
#include <QString>
#include <QWidget>

namespace kl {

inline int textWidth(const QFontMetrics &metrics, const QString &text)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
    return metrics.horizontalAdvance(text);
#else
    return metrics.width(text);
#endif
}

inline QScreen *screenAt(const QPoint &point)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    return QGuiApplication::screenAt(point);
#else
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        if (screen->geometry().contains(point)) return screen;
    }
    return nullptr;
#endif
}

inline void setPlaceholderTextColor(QPalette &palette, const QColor &color)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 12, 0)
    palette.setColor(QPalette::PlaceholderText, color);
#else
    Q_UNUSED(palette);
    Q_UNUSED(color);
#endif
}

inline QColor pixelColor(const QImage &image, int x, int y)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0)
    return image.pixelColor(x, y);
#else
    return QColor::fromRgba(image.pixel(x, y));
#endif
}

inline QColor pixelColor(const QImage &image, const QPoint &point)
{
    return pixelColor(image, point.x(), point.y());
}

inline qreal devicePixelRatioF(const QWidget *widget)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0)
    return widget->devicePixelRatioF();
#else
    return widget->devicePixelRatio();
#endif
}

} // namespace kl

#endif // KYLINMEMO_UICDMPAT_H
