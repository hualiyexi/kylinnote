#pragma once
#include <QIcon>
#include <QJsonObject>
#include <QString>
namespace kl {
namespace Branding {

// 品牌定制（白标）：启动时从本机读取一次 branding.json，允许单位覆盖
// 应用显示名与托盘图标。默认品牌为「麒麟备忘录」与内置「折纸对勾」品牌图标（#155AEF 蓝底圆角方 + 白色双折面对勾）。
//
// 约定：
// - 配置目录与素材都在仓库外，本模块只读，不写任何文件；
// - 任何配置损坏都只 qWarning 并回退默认，绝不阻止启动；
// - 白标优先级：自定义 displayName / logo 键独立生效，自定义图标优先于默认品牌图标；
// - 涉及 QIcon/QPixmap 的函数只应在 GUI 应用（QApplication）主线程调用。

// 重读品牌配置。只读取 JSON 文本，不创建 QPixmap，可在 QApplication
// 构造后调用；重复调用安全（每次先恢复默认再套用配置），便于测试。
// 搜索顺序（命中指目录下存在 branding.json 文件）：
//   1. 环境变量 KYLINMEMO_BRANDING_DIR
//   2. 数据目录 <dataDirPath>/branding
//   3. 可执行目录 <applicationDirPath>/branding（无 QCoreApplication 时跳过）
//   4. Linux: /etc/kylinmemo/branding
void load();

// 当前显示名；未定制或配置无效时返回默认「麒麟备忘录」。
QString displayName();

// 默认品牌显示名（「麒麟备忘录」）。供 DesktopBranding 等模块统一判断是否为自定义名称，
// 避免多处硬编码默认值漂移。
QString defaultDisplayName();

// 白标自定义图标；未配置 logo 或加载失败时返回 null QIcon（保持原白标契约）。
QIcon appIcon();

// 内置默认品牌图标：由原创母版 SVG 预渲染的 16/24/32/48/64/128/256 多尺寸 PNG 组成，
// 不依赖外部文件或 qsvgicon 图标引擎插件。需在 QApplication 主线程调用；
// 非 GUI（QCoreApplication）环境返回 null QIcon，绝不崩溃。
QIcon defaultAppIcon();

// 运行期有效图标：白标自定义图标优先，未配置或失效时回退 defaultAppIcon()。
// 用于系统托盘、应用窗口图标与提醒弹窗等。
QIcon effectiveAppIcon();

// 供本机 Web 界面消费的品牌摘要（由鉴权只读 API 返回）：
//   {"displayName": <当前显示名 string>, "logoPng": <string>}
// - logoPng 仅在确有合法自定义 QIcon 时，将其像素光栅化重编码为宽高均不超过 64px 的
//   PNG 并做纯 base64（不带 data: 前缀、文件路径、原始 SVG 或 URL；像素重编码同时
//   剥离原 SVG 可能携带的脚本/外部引用）。
// - 未配置自定义 logo、自定义图标无效或编码失败时 logoPng 为空字符串，前端回退默认 SVG。
QJsonObject webProfile();

// 最近一次 load() 命中的配置目录（绝对路径，不含文件名）；
// 没有命中任何目录时返回空串。
QString configDirectory();

// 最近一次 load() 解析出的 logo 绝对路径（相对路径已按配置目录展开）；
// 未配置 logo、未命中配置或配置无效时返回空串。只读接口，不触发图标
// 构建，可在 QCoreApplication 环境下使用（安装阶段的 DesktopBranding
// 通过它定位自定义图标）。
QString logoPath();

} // namespace Branding
} // namespace kl
