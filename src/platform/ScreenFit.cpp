#include "ScreenFit.h"

#include "../Common.h"

#include <QGuiApplication>
#include <QScreen>

namespace kl {

namespace {
// 与屏幕可用区的最小重叠比例，低于该比例视为已越界
const qreal kMinVisibleRatio = 0.30;
}

bool ScreenFit::screensReady()
{
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        return false;
    }
    QScreen *primary = QGuiApplication::primaryScreen();
    if (!primary) {
        return false;
    }
    const QRect avail = primary->availableGeometry();
    return avail.width() > 0 && avail.height() > 0;
}

static QRect clampInto(const QRect &win, const QRect &avail, const QSize &minimumSize = QSize(MinWidth, MinHeight))
{
    const int minWidth = qMin(qMax(1, minimumSize.width()), avail.width());
    const int minHeight = qMin(qMax(1, minimumSize.height()), avail.height());
    const int w = qBound(minWidth, win.width(), avail.width());
    const int h = qBound(minHeight, win.height(), avail.height());
    const int x = qBound(avail.x(), win.x(), avail.right() + 1 - w);
    const int y = qBound(avail.y(), win.y(), avail.bottom() + 1 - h);
    return QRect(x, y, w, h);
}

static QScreen *visibleScreen(const QRect &geometry, const QList<QScreen *> &screens)
{
    // 跨屏时优先使用窗口中心所在的屏幕。
    const QPoint center = geometry.center();
    const qint64 area = qint64(geometry.width()) * qint64(geometry.height());
    QScreen *best = nullptr;
    qint64 bestOverlap = 0;
    for (QScreen *screen : screens) {
        const QRect avail = screen->availableGeometry();
        if (avail.contains(center)) return screen;
        const QRect inter = avail.intersected(geometry);
        if (inter.isEmpty()) continue;
        const qint64 overlap = qint64(inter.width()) * qint64(inter.height());
        if (overlap > bestOverlap) {
            bestOverlap = overlap;
            best = screen;
        }
    }
    return best && area > 0 && qreal(bestOverlap) / qreal(area) >= kMinVisibleRatio ? best : nullptr;
}

QRect ScreenFit::fit(const QRect &geometry)
{
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (screens.isEmpty() || !geometry.isValid()) return defaultGeometry(0);
    if (QScreen *best = visibleScreen(geometry, screens)) return clampInto(geometry, best->availableGeometry());

    // 完全越界：回到主屏可用区，便签沿用默认大小。
    QScreen *primary = QGuiApplication::primaryScreen();
    if (!primary) primary = screens.first();
    return clampInto(QRect(geometry.topLeft(), QSize(DefaultWidth, DefaultHeight)), primary->availableGeometry());
}

QRect ScreenFit::fitWindow(const QRect &geometry, const QSize &minimumSize)
{
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (screens.isEmpty()) return geometry;
    QScreen *target = geometry.isValid() ? visibleScreen(geometry, screens) : nullptr;
    if (!target) target = QGuiApplication::primaryScreen();
    if (!target) target = screens.first();
    const QRect avail = target->availableGeometry();
    return avail.isValid() ? clampInto(geometry, avail, minimumSize) : geometry;
}

QRect ScreenFit::defaultGeometry(int cascadeIndex)
{
    QScreen *primary = QGuiApplication::primaryScreen();
    if (!primary) {
        const QList<QScreen *> screens = QGuiApplication::screens();
        if (screens.isEmpty()) {
            return QRect(100, 100, DefaultWidth, DefaultHeight);
        }
        primary = screens.first();
    }

    const QRect avail = primary->availableGeometry();
    const int step = 28;
    const int span = 12;   // 层叠 12 次后回到起点
    const int offset = (cascadeIndex % span) * step;

    int x = avail.x() + 120 + offset;
    int y = avail.y() + 100 + offset;

    QRect geo(x, y, DefaultWidth, DefaultHeight);
    if (x + geo.width() > avail.right() + 1 || y + geo.height() > avail.bottom() + 1) {
        geo.moveTo(avail.x() + 60, avail.y() + 60);
    }
    return clampInto(geo, avail);
}

} // namespace kl
