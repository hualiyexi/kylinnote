# 品牌覆盖（branding）

本文说明如何覆盖「麒麟备忘录」在客户端与网站的显示名和 Logo。品牌覆盖只改显示层，不改任何内部身份，见下文“不变项”。

## 客户端

### 配置查找顺序

启动时按以下顺序找 `branding.json`，第一个存在该文件的目录生效；都没有则使用默认品牌「麒麟备忘录」和「折纸对勾」品牌图标（`#155AEF` 蓝底圆角方 + 白色双折面折纸对勾，见下文“默认品牌图标”）：

1. 环境变量 `KYLINMEMO_BRANDING_DIR` 指定的目录；
2. 数据目录下的 `branding/`（Linux 为 `~/.local/share/kylinmemo/branding/`，Windows 为本机应用数据目录下的 `branding/`）；
3. 程序所在目录下的 `branding/`；
4. Linux 系统目录 `/etc/kylinmemo/branding/`（仅 Linux 参与查找）。

某个目录缺 `branding.json` 不算错误，继续找下一个；配置文件损坏、字段非法也只回退默认，不阻止启动。配置只在启动时读取一次，没有热重载。

### branding.json 字段

```json
{
  "displayName": "单位清单",
  "logo": "logo.svg"
}
```

- `displayName`：字符串，去除首尾空白后须非空且不超过 80 个字符，否则该键回退默认。
- `logo`：图片文件路径；相对路径相对配置目录解析，也允许绝对路径。图标要求能被 QIcon 真实解码（png/svg/ico 等），文件缺失或损坏时回退默认 Logo。
- 两个键各自独立覆盖：只写 `displayName` 就只换名字，Logo 保持默认；单键无效只影响该键。

`displayName` 生效的位置：应用显示名与命令行帮助、离线 WebUI 页签、便签/提醒弹窗标题、托盘提示与通知标题、“导出/导入备份”的文件名过滤器、Linux 自启项的显示名称。WebUI 的本机头像默认显示当前品牌 Logo（蓝底圆角方图标，无额外灰底圆块）；设置中可选内置单色头像“黑色”“白色”“朱砂红”（为衬托对比度分别放在浅灰/深灰色板底上），或选“无背景”头像（品牌蓝折纸对勾、完全透明背景、无底色块），也可“更换头像”上传本机图片（已有上传时出现“已上传”选项），并用“恢复默认”回到默认品牌 Logo；头像只保存在本机，不改变托盘、菜单、网站品牌，也不写入任务库或备份。

### 部署示例

给整个单位统一换名，把配置放进系统目录：

```
/etc/kylinmemo/branding/branding.json     # {"displayName":"单位清单","logo":"logo.svg"}
/etc/kylinmemo/branding/logo.svg
```

`KYLINMEMO_BRANDING_DIR` 优先级最高，会临时盖过数据目录与系统目录里的配置，适合测试或便携运行； unset 后按其余顺序正常生效。

### 银河麒麟开始菜单与桌面入口（CI 包可直接用）

从 1.3.0 起，deb 的安装脚本也会读取 `/etc/kylinmemo/branding/`。**先放品牌配置与图片，再安装同一个 CI 包**，无需修改源码或重新构建：

1. 安装时生成 `/usr/local/share/applications/KylinMemo.desktop`，其优先级高于包内 `/usr/share/applications/KylinMemo.desktop`；`Name` 与 `Name[zh_CN]` 使用 `displayName`。
2. 自定义 Logo 复制到 `/usr/local/share/kylinmemo/branding/active.<扩展名>`，菜单项用它的绝对路径作为 `Icon`；原始包内文件不被修改。
3. 升级时保留并刷新这套覆盖；卸载时只删除带本应用 managed 标记的文件，不碰管理员手工创建的其他菜单项。
4. 安装后从开始菜单新放到桌面的快捷方式会沿用单位名称和 Logo。**已经复制到桌面的旧快捷方式不会被自动改写**，删除旧副本后重新放置即可，避免覆盖用户桌面内容。

安装后修改了配置或素材时，刷新系统入口：

```bash
sudo /usr/bin/kylinmemo --refresh-system-branding
# 若桌面环境未立即刷新菜单缓存，且系统提供该工具：
sudo update-desktop-database /usr/local/share/applications
```

该刷新命令使用 `QCoreApplication`，不需要图形显示；系统 Qt 包与用户级包都可执行。坏配置或坏图片只回退对应默认值，不阻止安装。没有有效自定义时会移除本模块生成的覆盖，恢复默认“麒麟备忘录”。

### 不变项（升级与数据不受品牌影响）

品牌覆盖**不改变**以下技术身份；这些身份属于麒麟备忘录本身，不随显示名或 Logo 覆盖变化：

- 产品标识 `productId = kylinmemo`，安装身份 `install-info.json` 的校验口径不变；
- 数据目录（Linux 为 `~/.local/share/kylinmemo/`）与数据库 `kylinmemo.db`、锁文件；
- QSettings 的组织名/应用名（均为 `kylinmemo`）；
- DBus 服务 `org.kylin.KylinMemo`（路径 `/KylinMemo`）；
- Windows 自启 Run 键 `HKEY_CURRENT_USER\...\Run\KylinMemo`；
- Linux 自启文件 `~/.config/autostart/kylinmemo.desktop`（文件名与 `Icon=kylinmemo` 不变，仅 `Name=` 跟随 displayName）。

## 网站（server/site）

网站的品牌覆盖放在**运行数据**里，不进源码、不重建镜像：

- 覆盖目录：`server/data/branding/site/`（开发）与 `kylinmemo-deploy/data/branding/site/`（生产），两套 Compose 都以只读挂载到容器 `/usr/share/nginx/html/local`。
- 配置文件 `config.json`，四个字段，**值为空字符串表示不覆盖**：

```json
{
  "displayName": "",
  "title": "",
  "description": "",
  "logo": ""
}
```

- `displayName` 换页头品牌名（最长 80 字符）；`title` 换 `<title>`（留空时按 displayName 生成）；`description` 换 meta 描述；`logo` 换页头/主图/收藏图标。
- 镜像内置的 `server/site/local/config.json` 四个字段全为空，即“不部署覆盖 = 默认麒麟备忘录与现有 Logo”。
- 修改运行数据里的 `config.json`/Logo 文件后刷新页面即生效（页面以 no-cache 拉取 `local/config.json`），**无需重建镜像，也无需重启容器**。
- `logo` 只允许 `local/` 目录内的相对文件名：不能是绝对路径、不能含反斜杠、路径段不能为空或 `.` / `..`；图片加载失败自动回退默认 Logo。
- 首页与 `/s/` 统计管理页共用同一套覆盖（`/s/` 以 `../local/...` 前缀加载），换一次品牌两端同时生效。
- 运行数据不入 Git：仓库里 `server/data/`、`kylinmemo-deploy/data/` 均被忽略，本机测试用的覆盖文件不会带入版本库；生产值由管理员在生产机 `data/branding/site/` 下自行填写。

网站脚本按 Chromium 78 基线编写（不用 `:focus-visible` 等新特性）；改品牌逻辑后请以 Chrome 78 起步验证。

## 默认品牌图标（素材来源、母版与再生成）

默认 Logo 自 1.3.2（图标更新）起采用兄弟项目 Taskfold 的「折纸对勾」标识：短臂折面（68% 不透明度）与长臂主面构成折纸切面感，不包含文字、外部素材或外链依赖。图标来源与派生过程全部在本地完成，不调用图像生成服务或外网。1.3.1 的“角勾”几何已不再使用。

- **主图标母版（带背景版）**：`src/resources/icons/kylinmemo.svg` 为 `#155AEF` 蓝底圆角方（`rx=16`）+ 白色折纸对勾（短臂 68% 不透明度，在蓝底上呈浅蓝折面）。蓝底在浅/深任务栏与菜单上都有足够对比度。
- **三色单色母版（对齐原有黑 / 白 / 朱砂红三色）**：
  - 黑色：`src/resources/icons/kylinmemo-tray-black.svg`（`#000000`）
  - 白色：`src/resources/icons/kylinmemo-tray-white.svg`（`#FFFFFF`）
  - 朱砂红：`src/resources/icons/kylinmemo-cinnabar.svg`（`#D93829`）
  三者均为同一折纸几何、完全透明背景，可用于白标 `branding.json` 的 `logo` 或需要单色图标的场合。
- **无背景版（新增）**：`src/resources/icons/kylinmemo-transparent.svg` 为去掉蓝底方块的 `#155AEF` 品牌蓝折纸对勾，画布完全透明（无矩形底、无圆形底色），在浅色背景上直接显示双折面；配套 `src/resources/icons/kylinmemo-transparent.png`（256×256 RGBA，透明背景）供无 `qsvgicon` 插件的环境或桌面快捷方式直接选用。单位白标可直接在 `branding.json` 中写 `"logo": "kylinmemo-transparent.png"`（文件放在同一 `branding/` 目录）。
- **画布与兼容性**：全部母版统一 `viewBox="0 0 64 64"`、`width="64" height="64"`，折纸路径为 `M7 31 17 21 28 32v21z`（`opacity=".68"`）和 `M28 32 48 10l10 10-30 33z`。仅用 presentation 属性（`rect/path/g`、`fill`、`opacity`、`stroke`），Qt 5.5 / 5.12 QtSvg 与 Chrome 78 均可渲染，不用 CSS、滤镜、遮罩、外部引用、`<text>` 或 `currentColor`。
- **生成脚本**：`python tools/brand/generate_brand_assets.py`，可用 `--qmake` / `--cxx` 指定 Qt 5.12 与匹配的 MinGW（Windows 下需把 MinGW `bin` 加入 `PATH`）；脚本只用 Python 标准库 + 本地 Qt 编译一次临时 `QSvgRenderer` 光栅化程序（`tools/brand/svg_render.cpp`），不联网、不安装工具、不引入 Node 图像库。修改任一母版后重跑该脚本即可同步全部派生文件。
- **派生产物**（全部入库，构建期不需要 Python 或 QtSvg）：
  - `web/src/logo.svg`、`server/site/assets/kylinmemo.svg`：逐字节同主图标母版；前者供 WebUI 默认头像与当前产品图使用，后者供官网页头/主图使用；
  - `src/resources/icons/hicolor/<N>x<N>/apps/kylinmemo.png`：16/22/24/32/48/64/128/256，供没有 qsvgicon 的麒麟菜单/桌面兜底；`CMake` 另安装母版到 `share/icons/hicolor/scalable/apps/kylinmemo.svg`，`packaging/KylinMemo.desktop` 保持 `Icon=kylinmemo`；
  - `web/src/favicon.png`、`server/site/assets/favicon-32.png`：32px PNG favicon（Chromium 78 对 SVG favicon 支持不稳定）；
  - `packaging/windows/kylinmemo.ico`：16/24/32/48/64/128/256 多尺寸 ICO，由 `kylinmemo.rc` 与 Inno `SetupIconFile` 共用；
  - `src/app/BrandingLogoData.h`：Qt 内嵌多尺寸 PNG，默认应用图标（`Branding::defaultAppIcon()`）；
  - `src/app/TrayIconData.h`：从黑/白单色母版生成的 16/24/32/48/64 PNG 数据，仅用于原生托盘黑白变体；
  - `src/resources/icons/kylinmemo-transparent.png`：无背景版 256×256 PNG（透明背景）；
  - `web/src/assets/avatars/qilin-memo--{black,white,cinnabar,transparent}.svg`：分别与黑、白、朱砂红、无背景版母版逐字节一致，供 WebUI 四个内置头像选项引用。
- **优先级不变**：
  - 应用窗口图标（`main.cpp` / 提醒弹窗调用的 `TrayController::trayIcon()`）、默认托盘图标与白标 `Branding::effectiveAppIcon()` 一致：白标 `logo` 优先，未配置或失效时用默认折纸对勾图标；
  - WebUI 本机自定义头像与品牌 `logoPng` 覆盖优先于 `web/src/logo.svg` 默认产品图；网站 `local/config.json` 的 `logo` 覆盖逻辑不变；
  - 产品名、技术标识、包名与 Linux `Icon=kylinmemo` 图标名不随图标变化。
- **WebUI 内置头像候选与持久化**：`black`（黑色）、`white`（白色）、`cinnabar`（朱砂红）、`transparent`（无背景）四个稳定 ID。前三个保留浅灰/深灰圆形对比底色板以衬托纯黑或纯白折面；`transparent` 不设任何底色（`background-color: transparent`），默认头像 `default-avatar` 也直接显示自带圆角的蓝方图标、不垫灰底。SVG 仅含 `svg/g/rect/path` 与 presentation 属性，无脚本、`on*` 事件、`href`/`src`、`<use>`、`<image>`、`<font>`、`<style>`、`url()`、`data:` 或外部引用。头像偏好保存在本机 `avatarChoice` 设置，已有 `custom/black/white/cinnabar` 值继续有效，未知值回退 `custom`，与本文件的托盘偏好互不影响。

## 原生托盘图标黑白选择（本机 opt-in 偏好）

原生托盘菜单（`TrayMenu`，复用 `PopupMenu` 与 `ds::` 语义令牌）在“检查更新…”后提供子菜单“托盘图标”，包含三个互斥可勾选项（`QActionGroup` 排他，`QMenu` 原生键盘上下/回车导航）：

| 菜单项文字 | 稳定 ID | 偏好类/对象名 | 生效图标 |
| --- | --- | --- | --- |
| 默认品牌图标 | `default` | `TrayIconDefault` | `Branding::effectiveAppIcon()`（白标自定义 logo 优先，否则默认折纸对勾图标） |
| 黑色单色（浅色任务栏） | `black` | `TrayIconBlack` | 内嵌 `#000000` 多尺寸 PNG（适合浅色面板） |
| 白色单色（深色任务栏） | `white` | `TrayIconWhite` | 内嵌 `#FFFFFF` 多尺寸 PNG（适合深色面板） |

- **存储**：`TrayIconPreference`（`src/app/TrayIconPreference.h`）写入 `QSettings(IniFormat, UserScope, "kylinmemo", "kylinmemo")` 的键 `tray/iconVariant`，值仅为稳定字符串 `"default"` / `"black"` / `"white"`。缺失、空值或未知值一律回退 `default`。`--data-dir` / `KYLINMEMO_DATA_DIR` 设置的 `QSettings::setPath` 隔离同样对它生效。
- **作用范围**：选择立即调用 `QSystemTrayIcon::setIcon()` 并 `sync()` 落盘，下次启动 `TrayController` 构造时读取。**只改系统托盘自身图标**；应用窗口图标（`TrayController::trayIcon()` / `Branding::effectiveAppIcon()`）、任务栏/EXE 图标、WebUI 头像与 favicon、白标配置均不被改写。默认项仍遵循白标 `logo` 覆盖；黑白单色是用户针对本机任务栏背景显式开启的托盘显示偏好。
- **子菜单与动作对象名**：子菜单 `TrayIconMenu`，根菜单入口动作 `TrayIconMenuEntry`（文字“托盘图标”）。

## 测试

- `tests/tst_branding.cpp`：查找顺序（env 优先、数据目录兜底）、displayName/logo 独立覆盖、JSON 损坏/字段非法/图片缺失逐项回退、重复 load 状态刷新、内部身份不随 displayName 改变；默认蓝底折纸对勾像素特征（蓝底、白色主面、圆角外透明）；托盘偏好稳定 ID、默认值、未知值回退、持久化读写、黑白折纸对勾单色像素特征与透明外角、白标优先级（`QSettings::setPath` 隔离到临时目录）；系统菜单覆盖还测试 managed 文件保护、桌面字符串转义、原子刷新、图标扩展名切换和卸载清理。全部通过 `KYLINMEMO_BRANDING_DIR` / `KYLINMEMO_DATA_DIR` / `KYLINMEMO_DESKTOP_BRANDING_ROOT` 隔离在临时目录，不接触真实配置或 `/usr/local`。
- `tests/tst_webtaskapi.cpp` 与 `web/tests/tasks.test.mjs` 覆盖 `transparent` 头像选项的接口校验、持久化与无底色样式；`web/scripts/test-chrome78.mjs` 在 Chromium 78 实测四个内置色板、无背景选项点击与默认头像无灰底。
- `tests/tst_webdesktop.cpp`：托盘根菜单既有文字与几何/主题/HiDPI 契约（含新增“托盘图标”子菜单行），以及黑白单色选择的立即 `setIcon`、勾选互斥、持久化稳定 ID、窗口图标不变和键盘方向键/回车切换。
- 网站端覆盖属静态文件行为，用浏览器本地验证（基线 Chrome 78）：改 `server/data/branding/site/config.json` 后刷新首页与 `/s/` 核对名称、标题、描述与 Logo 回退。
