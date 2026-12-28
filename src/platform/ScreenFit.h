#ifndef KYLINMEMO_SCREENFIT_H
#define KYLINMEMO_SCREENFIT_H

#include <QRect>

namespace kl {

// 多屏坐标修正与窗管就绪判定
class ScreenFit
{
public:
    // 屏幕列表是否已可用（窗管可能晚于进程启动）
    static bool screensReady();

    // 将历史几何修正到当前屏幕布局内，返回值可直接用于 setGeometry
    static QRect fit(const QRect &geometry);
    // 小组件有自己的最小尺寸；换屏时尽量保留其原始宽高。
    static QRect fitWindow(const QRect &geometry, const QSize &minimumSize);

    // 新便签的默认几何：主屏可用区左上偏移处，带层叠位移
    static QRect defaultGeometry(int cascadeIndex = 0);
};

} // namespace kl

#endif // KYLINMEMO_SCREENFIT_H
