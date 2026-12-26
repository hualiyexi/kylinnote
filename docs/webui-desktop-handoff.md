# 麒麟清单 WebUI 重构交接文档

更新日期：2026-12-26。适用分支：`refactor/webui-desktop`（从 `main` 的 `be520b8` 切出）。

> **先看这一句**：主面板已经换成系统浏览器打开的本地 Vue 3 页面，SQLite、提醒调度、桌面便签、今日小组件和置顶提醒弹窗仍在原 Qt 常驻进程里。**这是开发中分支，不是可发布成品**：功能尚未与旧原生主面板对齐，旧面板 29 个源码文件仍在 `kylinlist_ui_fixtures` 里供旧测试链接，尚未物理删除；Linux 构建、CI 和用户级安装包在真实 Linux/麒麟上的执行尚未跑通验证。用户明确要求“一步到位”，不做双界面过渡期，不交付半成品。

相关文档：

- [交付方案与验收边界](webui-desktop-plan.md)：目标架构、并行分工约定、安装与更新原则。
- [兼容性基线](kylin-development-workflow.md)：双容器基线、已确认的真机反馈、现场待补验项。
- [构建文档](building.md)：新增了“WebUI 分支：先构建离线资源”一节。
- 本文末尾附有可直接复制给下一个 agent 的交接提示词。

---

## 1. 背景：为什么要做这次重构

### 1.1 原来的痛点

项目是个人自用的模仿滴答清单（Dida365）的本地任务软件，核心数据、任务、清单、重复规则、多提醒、桌面便签已经能用。但用户长期被 Qt 5.12 Widgets 的界面维护拖住：

- Qt 5.12 QSS 是 CSS 子集：无变量、无 `box-shadow`、无伪元素、无 flex/grid；圆角、阴影、无边框拖动/缩放都要自绘和原生窗口命中测试（仓库 `AGENTS.md` 记录了多轮返工结论）。
- 任务主面板代码体量膨胀且耦合：`TaskPanel.cpp` 约 2000 行、`TaskDetailWidget.cpp` 约 1185 行、`EntityCommands.cpp` 约 1200 行、`DatePickerPopup.cpp` 约 1060 行；再加上日历视图、桌面小组件、细节打磨，维护成本越来越高。
- 用户本人不熟悉 Qt Widgets 技术栈，而对 Web 前端更熟悉，希望把复杂主界面交给 Web，把必须拥有真实操作系统窗口的部分留给原生。

### 1.2 为什么不是 Go / Electron / Tauri / QML / Qt WebEngine

用户专门让调研了声称兼容 Linux 的 [OpenTodoApp/OpenTodo](https://github.com/OpenTodoApp/OpenTodo)（调研时最新 release v1.29.0）。核实源码和构建配置后的事实：

- OpenTodo 的 Linux ARM64 发布物是 **Go 服务端**，其“Linux 桌面界面”实际是浏览器里安装的 Web 应用（React 19 + Vite 8 + Tailwind CSS 4 + IndexedDB/Dexie + PWA），原生桌面窗口并不是它的 Linux 交付形态（移动端小组件才是原生）。
- 它的前端栈直接撞现场老浏览器红线：**Tailwind v4 和当前 Vite 默认构建目标都要求 Chrome 111+**；现场用户报告浏览器是 **Chromium 86**，本仓库保守兼容目标定为 **Chromium 78**。所以不能照搬它的前端栈。
- Tauri 2 依赖 WebKitGTK 4.1（官方文档示例基线为 Ubuntu 22.04 / Debian 12）；Flutter Linux 桌面支持从 Ubuntu 20.04 起步；都够不到早期银河麒麟 V10（Python 3.5.x、glibc 2.23 一档用户态）。
- Electron 自带 Chromium 虽可避开系统浏览器版本，但体积大、自带新 glibc 要求，与“离线塞进老麒麟并保证跑得动”的目标冲突；Qt WebEngine 同样依赖较新系统库并打破现有 `-no-opengl` bundle 基线。
- **换 Go 也不能保证双击 deb 成功**：用户实测旧麒麟上双击 deb 报安装失败，`sudo dpkg -i` 却能装上并运行。问题在银河麒麟的图形包管理器/软件源链路，不在 C++ 或 Go。因此决定自做用户级图形安装器，绕开系统 deb 安装器，而不是为此重写后端语言。

### 1.3 目标机器的真实已知信息（不要夸大）

- 主要目标：银河麒麟桌面操作系统 V10 SP1、飞腾 FT-2000 / ARM64；Windows x64 用于开发预览和辅助调试。
- 用户 2026-12-26 实测反馈：一台很老的麒麟机器上，近期兼容性 bundle 双击 deb 仍提示安装失败，`sudo dpkg -i` 安装成功，原生程序能运行。
- 用户回忆/报告：内核开机画面约为 **Linux 5.3.x**；浏览器为 **Chromium 86**；**glibc 未知**。没有确认完整系统补丁号、CPU 型号或该次安装包的具体架构标识，**不能据此宣称飞腾 FT-2000 已验收**。
- 更名前系统 Qt 小包曾在麒麟 V10 SP1 2503 x86_64 虚拟机实测可用；当前 KylinList 新库版本和飞腾 ARM64 真机都还需要用户实机试用。
- 固定构建基线不动：系统 Qt 小包在 `ubuntu:20.04`（glibc 2.31、发行版 Qt 5.12.8）；自带 Qt bundle 在 `ubuntu:16.04`（glibc 2.23、GCC 5、源码构建 Qt 5.12.8、`-no-opengl`、不带 `libGL`/`libEGL`/`libxcb-xinput0`、带 fcitx 插件）。C++ 保持 C++14，Qt 保持 5.12.8。

---

## 2. 已拍板的方案与原因（除非用户改主意，不要重开这些决策）

1. **主界面 = 系统默认浏览器打开的本地 WebUI**。Vue 3 + TypeScript + Pinia + Vite 编译为纯静态文件，随安装包离线携带，由本机 Qt 进程通过 `127.0.0.1` 动态端口提供 HTTP 和 API。不引入 Electron、Tauri、Qt WebEngine、QML、Go 服务或第二个数据库。
2. **Qt 常驻进程是唯一数据与系统能力中心**。持有唯一的 `TaskStore`、SQLite 连接、`ReminderScheduler`、托盘、单实例通道（`InstanceChannel`）和原生窗口。Web 与原生便签读写同一个 `TaskStore`，天然实时共享，不需要数据同步协议。
3. **必须有真实窗口的东西全部保留原生 Qt Widgets**：
   - 桌面便签（`NoteWidget` / `NoteManager`）：不是浏览器页面，关浏览器不影响。
   - 桌面小组件（新增 `TodayWidget`，原生窗口）：后续更多小组件也走原生。
   - **提醒必须是系统级窗口化弹窗**（用户原话强调：“提醒，也应该是窗口化的，因为必须要能从系统层面弹出来，只从 web 页面弹出来就不好了”）。由常驻 `ReminderScheduler` 触发独立的 `ReminderPopup`（置顶、无边框、自绘阴影、可完成/稍后/关闭/点标题打开详情），**关闭所有浏览器、不给浏览器通知权限也必须弹**。系统托盘气泡通知只是补充。应用完全退出后不承诺准点弹窗。
4. **一步到位，无过渡期，不保留原生主面板回退**。这是个人自用软件，不需要给用户做双界面迁移。开发分支里旧面板代码暂存于测试静态库仅为迁移回归用例；**最终交付前必须物理删除旧主面板及专用代码/资源/测试**。中途不发布、不推 Release。
5. **界面以滴答清单网页版实测为准，原 Qt 主界面源码补细节**。用户明确指示：“其实我们原 QT 的主界面对齐的已经差不多了，可以直接看它源代码来获取很多细节，当然，还是以网页版为准。”
6. **尊重原始图标，禁止手画简化替代品**。用户指出之前自绘的简化 SVG 丢掉了精致感。仓库 `src/ui/icons/IconData.gen.cpp` 本来就有 949 个从滴答 Web 客户端提取的原始图标几何数据，WebUI 现在直接复用它（详见 §5.6）。该素材版权属上游产品，仅限本个人自用项目，遵守 `THIRD_PARTY.md` 的边界，不对外分发品牌标识。
7. **Linux 离线安装走自有用户级图形安装器**。产出 `kylinlist_<版本>_<架构>_user-bundle.tar.gz`（+ `.sha256`），内含 Qt 运行库和直接双击的 Qt 图形安装器 ELF（中文名 `安装麒麟清单`）。装到 `~/.local/opt/kylinlist/`，不要 root、不调 `dpkg`、不碰麒麟 deb 图形安装器，卸载保留用户数据。同时**继续保留并测试原有两种 deb 和 Windows 安装包**。
8. **保留现有 CI 骨架、双 Linux 基线、包架构/依赖检查、安装启动测试和 `v*` 标签 Release**。前端在宿主机/CI runner 上用 Node 构建，绝不在 Ubuntu 16.04 老容器里跑现代 Node，也不在目标机运行 Node。

---

## 3. 硬性约束与安全边界（必须遵守）

- **遵守根目录 `AGENTS.md`**：Qt Widgets 自绘 8 条规则（圆角不用 `setMask`、阴影内容分开裁、浮层 flags、颜色只来自 `ds::` 令牌、原生 `windows`/`xcb` 平台验证窗口合成等）继续约束所有原生便签、小组件、提醒弹窗和安装器窗口。Web 页面只是浏览器里的 HTML/CSS，不冲突。
- **不碰真实用户数据做测试**：测试一律用 `QTemporaryDir`、`--data-dir` 或环境变量 `KYLINLIST_DATA_DIR` 指向临时目录，并隔离 `QSettings`（`QSettings::setPath` 到临时目录）。绝不读写本机真实的 `%APPDATA%/kylinlist` 或 Linux `~/.local/share/kylinlist`，不修改真实开机自启，不自动上报统计（`isolatedRun` 已禁用自启默认写入和自动统计/更新检查）。
- **绝不泄露启动凭据**：URL fragment 里的 `token` 是 256 位随机值。不打印到 stdout/stderr/日志/测试输出，不放查询串或 Cookie。测试里需要用时从 `launchUrl().fragment()` 解析并放 `Authorization: Bearer` 头。
- **滴答参考账号只读且已关闭**：用户曾亲自登录一个临时 Chrome（Playwright 启动、独立临时 profile，非默认浏览器 profile）供测量滴答网页版。全程只读取 DOM 标签/通用类名/`getBoundingClientRect`/计算样式，**没有读取或复制任务正文、Cookie、密码，也没有修改账号任何数据或截图账号内容**。该临时浏览器已在收尾时通过 `.tools/dida-reference-live/close` 信号正常关闭。后续如需再测网页细节，重新开独立临时 Chrome 请用户登录，不要在脚本里保存凭据。验收应用本身一律用本地合成数据。
- **安装与外发授权**：未经用户明确许可，不安装系统工具、不改系统软件源、不向外部发送源码/二进制/机器信息/报告。用户已批准的 npm 授权范围**仅限** `web/` 项目内依赖安装，且必须带 `--ignore-scripts --no-audit --no-fund`，不全局安装。下载新 Docker 基础镜像、apt 包、其他工具前要先问用户。
- **Git**：当前分支 `refactor/webui-desktop`，不要直接在 `main` 上做。仓库根目录有一个未跟踪文件 `NUL`（本次工作之前就存在），**绝对不要碰它、不要 `git add -A` 把它加进去**，提交时显式指定路径或用 `git add -u` 加显式新文件。本次已按用户要求做了一次阶段性 commit；后续 commit/push/PR 仍需用户明确指示。
- **如实汇报**：区分“写好了 / 编译过了 / 跑过测试了 / 真机验过了”。容器测试、Windows 测试、WSL 合成测试都不能冒充麒麟真机双击安装或飞腾 ARM64 实测。

---

## 4. 当前架构与请求链路

```text
系统默认浏览器 (Chromium 78+ / 现场报告 86)
  │  http://127.0.0.1:<随机端口>/#token=<256bit>&task=<id>&quick=1   (fragment 不进 HTTP 请求)
  │  JS 读取后立即 history.replaceState 去掉 hash，token 存 sessionStorage
  │  静态: GET / 或 /index.html 或 /assets/<hash>.{js,css,svg}   (无需 token，但严格 Host/路径白名单)
  │  API:  /api/v1/...  带 Authorization: Bearer <token>，写请求必须带精确 Origin
  ▼
Qt 常驻进程 kylinlist (C++14 / Qt 5.12.8)
  LocalWebServer (QTcpServer, 仅 127.0.0.1, IPv4, 自有精简 HTTP/1.1 解析)
    │  校验 Host / Origin / Sec-Fetch-Site / Bearer / Content-Length / Content-Type / 超时 / 连接数
    ▼
  WebTaskApi (同步在 GUI 线程执行，所有 TaskStore/窗口操作同线程)
    │  写前检查: m_notes->flushAll()（先把原生便签未存盘编辑落库）, m_restoring/m_updateBusy 检查
    ▼
  TaskStore ──► SQLite (唯一数据库，与原生便签/提醒共用)
    ├── NoteManager ──► NoteWidget (原生桌面便签窗口)
    ├── ReminderScheduler (15s 轮询 + 唤醒/激活检查, UUID 级去重投递) ──► ReminderPopup (原生置顶窗口)
    ├── TodayWidget (原生今日小组件窗口，托盘“今日小组件”打开)
    └── TrayController (托盘菜单：打开主界面、新建任务、今日小组件、显示/隐藏便签、统计、备份、恢复、检查更新、退出)
```

### 4.1 `LocalWebServer`（`src/localweb/`）

- Qt 5.12 没有公开 HTTP 服务端 API，因此用 `QTcpServer`/`QTcpSocket` 自己实现了受限 HTTP/1.1 子集（不引第三方依赖，保证老基线能编译）。
- 安全模型：
  - 只监听 `QHostAddress::LocalHost`（127.0.0.1），`NoProxy`，最多 16 个并发连接，每连接 5 秒绝对超时，头最大 16 KiB，请求体最大 1 MiB，单静态资源最大 16 MiB。
  - `Host` 必须精确等于 `127.0.0.1:<port>`；拒绝重复头、折行、Transfer-Encoding、Upgrade、Expect；非 GET 仅允许 API 路径的 POST/PATCH/PUT/DELETE。
  - 写请求和带 `Origin` 的请求必须 `Origin: http://127.0.0.1:<port>`；`Sec-Fetch-Site` 若非空只能是 `same-origin` 或 `none`（拒绝跨站 `cross-site` 和 `Origin: null`）。前端 `fetch` 显式设了 `referrerPolicy: 'same-origin'`，所以同源请求 Origin 正常。
  - API 必须 `Authorization: Bearer <token>`（查询串 `?token=` 和 Cookie 明确无效，有测试覆盖）。
  - 静态文件只允许 `/`、`/index.html` 和 `/assets/` 下的白名单扩展名（js/css/svg/png/webp/jpg/jpeg/woff2/woff/ttf），拒绝 `.map`、数据库文件、符号链接和逃逸路径。
  - 响应头：`Cache-Control: no-store`、`X-Content-Type-Options: nosniff`、`X-Frame-Options: DENY`、`Referrer-Policy: no-referrer`、严格 CSP（`default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'`）。**注意：因为 CSP 禁止 inline style，图标里的 `<style>` 标签必须剥掉改写成 SVG 属性，`icon-sprite.mjs` 已经处理了 `more` 图标。**
- **会话轮换 `rotateSession()`（本次收尾新增）**：`importBackup` 成功覆盖数据库后立即轮换 token。原因：恢复后的备份可能包含与恢复前相同 ID、相同 revision 的任务，旧标签页如果还能写，会把旧草稿覆盖到恢复后的数据上。另外修复了一个真实 bug：如果请求头已通过旧 token 校验、body 还在分段上传途中发生了轮换，原逻辑会在中途直接 401 并带未读完 body 关闭 socket，导致 Qt 客户端收到连接重置（状态码 0）而不是 401；现在先把有界请求体读完，再检查 `authenticatedSession == token` 返回 401。已用 `test_localweb` 单测和 `test_webdesktop` 连续 15 次复跑验证稳定。
- 前端收到 401/403 会把 `expired` 置为 true，提示“连接已失效，请从托盘重新打开麒麟清单”。恢复备份后旧页面就是这样安全失效的，不会串写。

### 4.2 `WebTaskApi`（`src/app/WebTaskApi.h/.cpp`）

所有写入都带十进制字符串 `revision`（后端 `Entity` 不存 revision，存在 `StoredEntity` 里，因此给 `TaskStore` 新增了 `entityRevisions()` 返回 `QHash<QString, qint64>`）。版本不匹配返回 409，错误信息为中文且不泄露内部路径。完成、放弃、回收/恢复都是独立命令，不允许与普通字段混在一个 PATCH 里部分成功。

当前支持的路由（前缀 `/api/v1`）：

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/tasks` | 快照 `{tasks, lists, folders, sections, inboxId}`；任务含 `id,title,body,completed,abandoned,revision(string),listId,sectionId,sortOrder,desktopOpen,starred,kind,status,deleted,parentId,priority,allDayDate,effectiveDate,startAtUtcMs,dueAtUtcMs,createdAtUtcMs,updatedAtUtcMs,completedAtUtcMs,tags,recurrence,reminders[{id,triggerAtUtcMs,delivered}],checklist[{id,text,done}]`；清单含 `folderId,icon,color,sortOrder` |
| POST | `/tasks` | `{title, listId?, allDayDate?}` 或 `{title, parentId}`（子任务继承父清单，不与 listId/allDayDate 混传）；清单 `kind == note` 时调 `store.createNote` |
| PATCH | `/tasks/{id}` | 普通字段 `{revision, title?, body?, starred?, priority?, tags?, sectionId?, allDayDate?, startAtUtcMs?, dueAtUtcMs?, recurrence?}`；或单独 `{revision, completed}` / `{revision, deleted}` / `{revision, abandoned}` |
| POST | `/tasks/{id}/drop` | 原子拖放：`{orderedIds,targetSection,targetDate?,pinned?,detachParent?,adjustDate?,adjustPinned?,targetParentId?}`，复用 `TaskStore::moveEntityForDrop`；当前 Web 界面只开放同清单默认排序，固定 `adjustDate=false, adjustPinned=false` |
| PUT | `/tasks/{id}/desktop-note` | `{open: bool}`，通过 `KylinListApp` 注入的 `m_desktopHandler` 调 `TaskStore::saveDesktopState` 开关本机原生便签；只有进行中未归档任务可贴桌面 |
| POST | `/tasks/{id}/reminders` | `{triggerAtUtcMs}`（epoch 毫秒 number）新增一条提醒，返回更新后的 `{task}` |
| DELETE | `/tasks/{id}/reminders/{reminderId}` | 校验提醒属于该任务后按提醒 UUID 删除，不动同任务其他提醒 |
| POST | `/tasks/{id}/checklist` | `{revision, text}` 新增检查项 |
| PATCH | `/tasks/{id}/checklist/{itemId}` | `{revision, done}` 勾选/取消检查项 |
| DELETE | `/tasks/{id}/checklist/{itemId}` | body `{revision}`（JSON）删除指定检查项 |
| POST | `/lists` | `{name, kind?}`（`task` 或 `note`）新建清单 |
| PATCH | `/lists/{id}` | `{revision, name?, folderId?, icon?, color?}` 编辑普通清单，或单独 `{revision, archived}` 归档/取消归档 |
| POST / PATCH / DELETE | `/folders[/{id}]` | 新建/改名及 emoji/删除文件夹；写操作带字符串 `revision`，删除返回完整快照，清单移至顶层且任务保留 |
| POST / PATCH / DELETE | `/sections[/{id}]` | 新建/改名/删除分区；删除返回完整快照，任务移至未分区且内容保留 |
| GET / PUT | `/settings` | 读取设置 / `{autostart: boolean}` 修改登录自启；`KylinListApp` 注入平台处理器，隔离运行不读真实自启且拒绝写入 |

**两个容易误解的数据语义（重要）**：
- 接口和前端字段 `starred` 实际映射的是 `TaskStore` 的 `pinnedAt`（置顶），UI 文案已经统一改为“置顶 / 取消置顶 / 已置顶”，图标用 `pin-task` / `pin-task-section`（`pin-task-section` 是图钉样式）。如果要恢复滴答的“星标/重要”独立语义，需要改模型映射，不要混着叫。
- `EntityKind::Note`（笔记，存在于笔记清单里）与 `DesktopNote`（桌面便签投影，`desktopOpen`）是两回事。笔记可以贴到桌面成为便签；关掉便签只关闭投影（`desktopOpen=false`），不删除任务或笔记。

### 4.3 `KylinListApp` 装配与原生提醒

- `src/main.cpp`：`--background` 或 `--smoke-test` 时 `startHidden=true`，不会自动弹浏览器；普通启动且无 `--background` 时打开浏览器。`setQuitOnLastWindowClosed(false)` 保持常驻。
- `KylinListApp::init`：打开 `Database` → 建 `TaskStore` → 建 `NoteManager` → `startWeb()`（失败则 init 失败并弹错）→ `TrayController` → 连接托盘/便签/单实例信号 → `m_notes->restoreAll()` → `InstanceChannel` → `ReminderScheduler` → `setupUpdates()` / `setupStats()` → 非隐藏则 `openTask()`。
- 静态资源查找（`startWeb`）：先找 `<exe目录>/web/index.html`（Windows 和构建树 `bin/web`），Linux 下找不到则按前缀回退到 `../share/kylinlist/web` 或（bundle 布局 `lib/kylinlist/kylinlist`）`../../share/kylinlist/web`。
- 浏览器启动 `openTask(id, quickAdd)`：URL 为 `m_web->launchUrl(id)`（fragment `#token=...&task=...`），需要快速添加时追加 `&quick=1`。Linux 用 `QProcess::startDetached("xdg-open", ...)` 并**显式移除 `LD_LIBRARY_PATH`、`QT_PLUGIN_PATH`、`QT_QPA_PLATFORM_PLUGIN_PATH`、`QT_QPA_PLATFORM`**，防止自带 Qt bundle 的库和插件污染系统浏览器；Windows 用 `QDesktopServices::openUrl`。
- 原生提醒弹窗 `showReminder(entityId, reminderId)`：按提醒 UUID 建 key 防重复窗口（`m_popups`），`ReminderPopup` 是顶层 `Qt::Tool | Frameless | WindowStaysOnTop | NoDropShadow` 窗口，按钮支持打开详情（`openTask(id)`）、完成（先 `m_notes->flushAll()` 再 `setCompleted`）、关闭（不改任务状态）、延迟 15/30/60/180 分钟（`snoozeReminder(reminderId, minutes)` 只移动对应那条提醒）。`taskChanged`、`groupsChanged`、`tasksReset` 都会重验并关闭已失效弹窗（如任务被完成、删除、归档）。
- 托盘菜单（`TrayController`）有“打开待办面板”（发 `panelRequested` → `openTask()` 打开 WebUI）、“新建任务”（带 `quick=1` 打开网页并聚焦快添）、“新建桌面便签”（`m_notes->createNote()` 原生便签）、“显示/隐藏桌面便签”，以及新增的“今日小组件”“使用统计…”“导出备份…”“覆盖恢复…”“检查更新…”“退出”。单击/双击托盘图标同样打开 WebUI。统计、更新、备份恢复当前复用原生 `StatsDialog`、`UpdateDialog` 和 Qt 文件对话框，是一次过渡接线：最终这些功能在 WebUI 里也要有入口（见 §7.3）。

### 4.4 Web 前端结构与行为（`web/src/`）

- 入口 `main.ts`：`readLaunch(window)` 解析 fragment（`launch.ts`），清掉地址栏 hash，token 存 `sessionStorage['kylinlist.session']`，同标签页刷新可恢复会话；新 token 进来时会清掉旧会话遗留的未提交草稿缓存 `kylinlist.pending`。
- 状态 `tasks.ts`（Pinia setup store）：
  - `shallowRef` 存快照，5 秒定时轮询（页面隐藏时暂停）+ 窗口 focus / visibilitychange 时刷新。
  - 代次号 `generation` 防止迟到的 GET 覆盖刚完成的写入；写入期间暂停轮询。
  - 详情草稿 `draft` 只跟踪 `title` 和 `body`（800ms 防抖自动保存 + `Ctrl+S` 立即保存）；输入法组词 `compositionstart/end`（含 `keyCode === 229` 判断）期间不触发保存；保存过程中继续输入的字符会保留在新 revision 上继续保存。
  - 409 冲突不丢草稿，界面显示冲突提示、可查看服务端最新版本并选择放弃重载。
  - 切换任务/视图前 `flush()` 草稿，失败则阻止切换并提示；`beforeunload` 在有脏数据时拦截，`pagehide` 把未提交草稿写入 `sessionStorage` 供同标签页恢复（恢复时若 revision 已变会标冲突而不直接覆盖）。
- 视图与组件：
  - `App.vue`：左侧 50px 工具栏（任务、日历、搜索 `Ctrl+K`、笔记、底部设置）、240px `Sidebar`、中间 `TaskPane` 或 `MonthView`（布尔 `monthOpen` 切换，不改 store 的 scope）、右侧 `DetailPane`（`:key="store.draft?.base.id"` 保证切换任务重置内部状态）、清单/文件夹/分区/设置对话框与全局撤销 Toast。快捷键：`Ctrl+S` 保存、`Ctrl+K`/`Ctrl+F` 搜索、`Alt+N` 聚焦快添、`Esc` 关详情/抽屉。注意 **`Ctrl+N` 被浏览器保留新建窗口，Web 端改用 `Alt+N` 并在输入框上标了 `aria-keyshortcuts`**。
  - `Sidebar.vue`：智能视图（所有、今天、明天、最近 7 天、已置顶、已贴桌面）、收集箱、顶层清单与文件夹混合排序/折叠、清单归属和外观（含已归档折叠、新建清单/文件夹）、底部历史视图（已完成、已放弃、回收站）、底部 78px 迷你周历条（点某天进入 `day:YYYY-MM-DD`）。
  - `TaskPane.vue`：64px 标题栏（折叠侧栏按钮、标题、排序菜单、更多菜单）、39px 快添栏（带日期与可选分区，回车添加）、分组任务行（40px 高、17px 原生复选框图标、标题、说明图标/重复图标/提醒铃/桌面图标、右侧清单名与日期、悬停显示置顶按钮），上下方向键在行间移动。排序菜单支持默认/日期/优先级/创建时间/标题；**默认排序在同清单内可用 HTML5 拖放持久化，其他模式仍仅前端视图排序**。普通清单可新建/编辑分区，快速添加和详情均可分配分区。
  - `DetailPane.vue`：48px 顶栏（关闭按钮窄屏显示、复选框、日期与提醒 chip、提醒铃、信息弹层含创建/修改/完成时间和字数）、父任务链接、标题 input（Enter 聚焦正文）、正文 textarea（支持 `Ctrl+B`/`Ctrl+I`/`Ctrl+Shift+X` 插入 Markdown 标记，底栏“文本格式”菜单有更多标记）、检查项列表与连续回车添加、标签显示、提醒列表（单条删除）、子任务列表与添加、底栏（所属清单、保存状态/保存按钮、文本格式、更多操作：优先级 4 色旗帜、子任务、检查项、放弃/恢复、标签编辑对话框、置顶、贴到桌面、移到回收站/恢复）。
  - `ScheduleDialog.vue` + `DateGrid.vue`：260×540 的日期/提醒弹窗，处理北京时间（`Asia/Shanghai`）转换、全天/起止时间、每天/每周/每月/自定义 RRULE、多提醒增删；不是独立日历页。
  - `MonthView.vue` + `month.ts`：独立月视图（工具栏第二个图标进入），周一至周日 42 格，按 `effectiveDate` 聚合可见任务，日格预览前 2 项，点日期弹窗可查看全部、勾选完成、向收集箱添加当日任务且不改变当前月份，支持方向键移动焦点。
- 时间处理统一走 `views.ts` 里的 `Intl.DateTimeFormat('zh-CN', { timeZone: 'Asia/Shanghai', ... })`，与 Qt 端默认 `Asia/Shanghai` 一致，不依赖浏览器所在时区（有对应测试覆盖 UTC 跨日边界）。

### 4.5 图标管线（复用原库，别再手画）

- 数据源：`src/ui/icons/IconData.gen.cpp`（949 条 `IconEntry{id, viewBox, rootAttrs, body, mono}`，由 `tools/generate_icons.py` 从历史素材生成，不要手工编辑这个生成文件）。
- 构建插件 `web/icon-sprite.mjs`：Vite 构建和 dev 时读取该 `.cpp`（`fs.readFileSync` + 正则解析每条 `IconEntry`），只提取 `web/src/icons.ts` 里声明的图标（含 `today-icon-1..31`、星期变体、`priority-1..3` 等共 104 个 symbol），拼成一个隐藏的 `<svg><symbol id="kl-...">…</symbol></svg>` sprite 注入 `index.html` 的 `<body>` 开头。
  - `mono == true` 的条目根节点写 `fill="currentColor"`；多色条目（如 `priority-1..3`）保留原始根属性和内部 `fill="#4772FB"` 等颜色，保留原始 `viewBox`（例如侧栏工具图标是 `0 0 28 28`，`md-tl-text` 是 `0 0 16 16`，不强行塞进 24×24）。
  - 把 `more` 图标里内嵌的 `<style>#more .st0…</style>` 替换为 `fill-rule="evenodd" clip-rule="evenodd"` 属性，并对所有选中图标断言不含 `<script>/<style>/<foreignObject>`、内联 `style=` 或 `href=`，保证严格 CSP 下零告警。
  - 内联在 HTML 里使 `index.html` 约 303 KB（gzip 约 79 KB），本地回环加载无压力，且符合 `assetsInlineLimit: 0` 与 CSP `img-src 'self'`（没有用 `data:` URL）。
- `web/src/icons.ts` 维护“语义名 → 原始图标 ID”映射，`Icon.vue` 只渲染 `<svg><use href="#kl-..."/></svg>`。支持 props：`name, size(默认20), filled, day(1-31 用 today-icon-N), weekday(0-6 用 today-icon-su..sa), priority(1-3 用 priority-N)`。`TaskCheck.vue` 用 `checkbox`（常态）/ `hover-checkbox`（悬停）/ `completed`（已完成）/ `abandoned`（已放弃）原图标切换，CSS 控制显隐。
- 需要新图标时：先在 `IconData.gen.cpp` 里 `grep` 找现成 id（参考 `AppIcons.cpp` 的 `iconNameFor` 映射表），加进 `icons.ts` 的 `icons` 和需要额外引入的 `iconIds` 集合，`npm test` 里 `icons.test.mjs` 会自动验证能否提取、CSP 是否安全。

### 4.6 安装身份、自启与用户级离线安装器

- **安装身份 `user-bundle`**（`src/app/updates/InstallIdentity.cpp`）：
  - Linux 可执行文件 canonical 路径在 `/usr` 或 `/usr/local` 下：按布局校验 `system-qt`（`bin/kylinlist`）或 `bundled-qt`（`lib/kylinlist/kylinlist`），保持原有规则。
  - 其他路径下 `.../lib/kylinlist/kylinlist`：必须读**同一 prefix** 下 `share/kylinlist/install-info.json`，且 `variant` 必须严格等于 `user-bundle`，拒绝符号链接逃逸，无环境变量覆盖回退。
  - `UpdateService` 对 `user-bundle` 禁用 v1 更新源的自动检查和下载/安装（因为 v1 更新清单只有 deb/zip 六目标格式，混入 user-bundle 会让旧客户端校验失败），引导用户使用自有安装器升级。`KylinListApp::evaluatePendingInstall` 也增加了 platform/arch/installVariant 与 pending 记录一致性检查，避免 user-bundle 误确认遗留的 deb pending 状态。
  - `build.sh` 构建用户安装包时：从 bundle deb 提取 `usr/` 内容，把 `install-info.json` 的 variant 改写为 `user-bundle` 后重算全量 SHA-256 清单 `.kylinlist-files`。
- **自启 `src/platform/Autostart.cpp`**：
  - `user-bundle` 使用独立的 `$XDG_CONFIG_HOME/autostart/kylinlist-user.desktop`（带 `X-KylinList-Managed=user-bundle` 标记），`Exec` 指向稳定入口 `.../current/bin/kylinlist --background`（双层转义已测）。拒绝接管非受管文件、符号链接、硬链接（link count != 1）、非本人拥有的文件，原子替换写入。
  - Windows 注册表逻辑未变。Windows 上 `test_autostart` 会 QSKIP Linux 专属用例，需在 Linux 容器/CI 跑。
  - **尚未接通默认自启**：`KylinListApp::initializeDefaultAutostart()` 白名单仍是 `setup / system-qt / bundled-qt`，**故意**没加 `user-bundle`，原因见 §7.2 的共享设置风险，留给下一个 agent 和用户确认策略后处理。
- **用户级离线安装器 `packaging/user-installer/`**（6 个文件）：
  - `build.sh`：在 Ubuntu 16.04 bundle 构建完成后运行（已接入 `packaging/ci-build-legacy.sh`）。要求 `QMAKE` 指向 5.12.8 的 qmake。提取 deb 的 `usr/` 到私有临时目录，校验包名/架构/版本/SHA256、改写身份为 `user-bundle`、用 g++ `-std=c++14 -fPIC` 编译 `installer.cpp` 为中文名 ELF `安装麒麟清单`，设置 `DT_RPATH=$ORIGIN/lib/kylinlist`（用 `--disable-new-dtags` 生成旧式 RPATH 以覆盖 Qt 库间的传递依赖）和 `$ORIGIN/lib/kylinlist/plugins` 的 `qt.conf`，检查 `readelf` 架构和 `ldd` 确实解析到包内 Qt5Core/Gui/Widgets。产出 tar.gz（`--owner=0 --group=0 --numeric-owner`）和 `.sha256`，用硬链接发布避免覆盖已有文件。
  - `installer.cpp`：Qt Widgets 图形窗口，显示版本/架构/安装位置，按钮执行安装/更新、卸载、安装后立即启动。支持 `--check-ui` 参数：创建并显示界面后立即退出（供 CI Xvfb 冒烟，返回 0）。不依赖系统 Qt（靠 RPATH）或 zenity。
  - `transaction.sh` + `payload.sh`：实际事务逻辑。要求非 root、`umask 077`；检查 `~/.local/opt/kylinlist` 及父目录属主/权限/符号链接；检查架构、`user-bundle` 身份、磁盘空间、`web/index.html` 与 `assets/*.js`、`*.css` 存在、全量 `.kylinlist-files` SHA-256 匹配（`regular_tree` 拒绝符号链接、硬链接数 >1、setuid/setgid 文件）；检查 `xdg-open` 或浏览器命令存在（只检查不启动）；检测运行中的程序并拒绝运行中覆盖和降级；在 `versions/.staging-*` 暂存并用独立 HOME/XDG 运行 `"$stage/bin/kylinlist" --background --smoke-test --data-dir "$probe/data"`（X11 `QT_QPA_PLATFORM=xcb`）做真启动自检；通过后原子切换 `current` 软链，保留上一个版本目录供回滚；写 XDG 菜单 `KylinList-User.desktop`（独立文件名，不覆盖系统 deb 菜单）。卸载只删受管版本、菜单和带标记的自启文件，不动 `~/.local/share/kylinlist` 等数据目录。
  - `test.sh`：不带参数时在任意 Linux 普通用户下跑纯合成测试（不依赖 Qt，已在本机 WSL 通过）；带 `<tar.gz>` 参数时校验真实包、Xvfb 下验证安装器 `--check-ui` 加载了 `libqxcb.so`、真实安装、菜单与身份、应用 `--smoke-test`、覆盖重装切换 `current`、卸载保留数据。已接入 CI Ubuntu 16.04 无系统 Qt 镜像（`--user 1000:1000 --network none`），但**尚未真正在 CI 跑过**。

---

## 5. 界面与图标对齐基准（后续微调照此核对）

### 5.1 滴答网页版实测几何（视口 1889 × 917 CSS px）

| 区域 | 实测值 |
|---|---|
| 左侧工具栏 `.rail` | x=0，宽 50，背景 `#f5f5f5`；顶部图标 y≈16；单元格高 50，图标 28×28；激活图标品牌蓝 |
| 导航栏 `.sidebar` | 从 x=50 起宽 240，白底 |
| 中央任务区 `.tasks` | 从 x=290 起宽 ≈936.86（1889 - 290 - 662.14） |
| 右侧详情 `.detail` | 从 x≈1226.86 起宽 ≈662.14（约 `35vw`），左侧 1px 分隔线 |
| 导航行 | 高 36，间距 2，左右外边距 10、内边距 12，圆角 10，选中背景黑色 6%，图标 20×20，计数 12px |
| 底部迷你周历 | 高 78，日格 28 |
| 任务区标题栏 | 高 64，内边距 `0 22px`（折叠图标 20px），标题 20px/28px 字重 600 |
| 快速添加框 | 高 39，左右内缩 20，圆角 10，背景黑 3%，下方间距 16 |
| 分组标题 | 高 28，14px/21px 字重 600 |
| 任务行 | 高 40，17px 复选框位于行内约 x=34，标题约 x=58，分隔线从标题处起黑色 5%，清单名靠右 12px |
| 颜色/字体 | 正文 `#191919` 14px/21px 常规；次要色 `rgba(25,25,25,.4)`；品牌蓝 `#4772FA`；高优先级 `rgb(225,62,57)`（图标库自带 `#D52B25` 旗帜，保留原图标色）；逾期 `rgb(224,49,49)` |

当前构建在隔离 Chrome 1889×917 下实测：`.rail=50`、`#sidebar=240`、`x=50`、`.tasks` 宽 `936.86`（x=290）、`.detail` 宽 `662.14`（x≈1226.86）、`.task-header` 高 `64`、`.quick-field` 高 `39`、`.task-row` 高 `40`、`.detail-header`/`.detail-footer` 高 `48`，与参考一致。

### 5.2 与旧 Qt 不一致时怎么取舍

旧 Qt 数值与网页实测不同的地方，**以网页为准**，已写进 `docs/webui-desktop-plan.md` 的“界面校准顺序”：

- 旧 `TaskPanel` 工具栏宽 52 → 网页实测 **50**；图标 28（`list-sidebar` / `search-sidebar` 原 viewBox 就是 `0 0 28 28`）。
- 旧 `TaskPanel` 快速添加外框高 40 → 网页实测 **39**。
- 旧 `TaskDetailWidget` 上下栏各 48、内容左右留白 24、标题高 32（现网页详情标题字号 18/600，单行 input，Enter 聚焦正文；旧 Qt 细节可继续对照 `TaskDetailWidget.cpp`）。
- 详情展开时，部分操作收纳在底栏“详情更多操作”菜单（贴桌面、置顶、子任务、检查项、标签、优先级、放弃、回收站），顶栏保持简洁（参考 Qt 顶栏只有完成、日期/提醒、信息，避免旧版信息层级过多的问题）。
- 未测到的交互优先看旧源码：`TaskDetailWidget.cpp`（详情字段、回车、快捷键）、`TaskDelegate.cpp`（行内图标与悬停态，行 262-276 定义了 `checkbox`/`hover-checkbox`/`completed` 三态）、`TaskPanel.cpp`（菜单、拖放、快捷键）、`DatePickerPopup.cpp`（日期与重复语义）、`src/ui/design/QssBuilder.cpp` 与 `design/ThemeManager`（颜色和尺寸令牌）。删除旧文件后可用 `git show be520b8:<路径>` 查看。
- `starred` 与“置顶”的取舍见 §4.2：当前用置顶（`pin-task` 图钉）替代了之前自绘的星形，符合现有数据模型；若用户想要滴答的星标五角星样式，先在 `IconData.gen.cpp` 里找现成星形 id 并和用户确认语义。

---

## 6. 已经完成并实测验证的内容（精确区分验证环境）

### 6.1 Windows 本机已实测通过（Qt 5.12.8 mingw73_64、MinGW 7.3、Release）

- **全量编译链接通过**：`kylinlist.exe`（正式程序，已不含旧面板 29 个单元）、全部 10 个测试可执行文件、`kylinlist_ui_fixtures` 静态库。
- **CTest 全量 10/10 通过（offscreen 环境）**：`tasks`、`ui`（含全部旧用例 + 新增用例）、`updates`、`stats`、`branding`、`localweb`、`webtaskapi`、`todaywidget`、`autostart`（Windows 上 Linux 专属用例主动 QSKIP）、`webdesktop`，总耗时约 38 秒。
- **原生 `QT_QPA_PLATFORM=windows` 窗口验证通过**：
  - `test_ui.exe backgroundReminderIsIndependentOfBrowser`：隔离 `KylinListApp` 隐藏启动（不开浏览器），过去到期的提醒弹出独立顶层 `ReminderPopup`（无父窗口、带 `WindowStaysOnTopHint`），未来提醒不弹；点延迟 15 分钟只移动该条提醒、任务未完成、另一条提醒时间不变；到第二个时间再次弹出；点完成按钮后任务完成、弹窗关闭。
  - `test_ui.exe applicationRestoreCoordinatesEditorsAndReminders`：应用恢复与提醒协调（原有测试改接 Web 后仍通过）。
  - `test_webdesktop.exe`：起真实 `KylinListApp` 回环 HTTP → POST 创建中文任务 → PUT desktop-note 打开真实原生便签窗口（`NoteWidget` 可见且是顶层窗口）→ 在原生便签 `MarkdownEditor` 输入文字未等自动保存直接关窗 → GET 立即读到正文且 `desktopOpen=false`（证明写前 `flushAll` 生效）→ 创建两条未来提醒并用 `scheduler->checkDue()` 驱动 → 验证到期前不弹、到期弹 1 个置顶窗口、重复 checkDue 不重发、关闭弹窗不改任务、第二条到期再弹、点标题触发打开指定任务 ID → 导出 `.klb` 备份、导入失败时 token 不变、成功恢复备份后旧 token 的 GET 和 POST 均返回 401、新 token 正常读取。
- **`test_webtaskapi.exe` 在 `QT_QPA_PLATFORM=windows` 下 14 项全过**（含 11 个业务/初始化清理 + 新增的 `checklistCommands`、`checklistOwnershipAndState`、`abandonAndResume`，覆盖多提醒归属/防误删/投递状态、检查项增删改查版本校验、放弃与恢复不误撤销已完成重复任务）。

### 6.2 Web 前端与真实浏览器联动已实测通过

- `npm --prefix web test`：**15 个 Node 测试全部通过**（`icons.test.mjs`、`month.test.mjs`、`tasks.test.mjs`），覆盖图标提取与 CSP 安全、月视图边界与闰月、fragment 消费与草稿隔离、大整数 revision 精度、完成独立提交、轮询不覆盖脏草稿、迟到 GET 不回滚、服务停止保留草稿、多提醒增量增删、检查项按最新 revision 串行写入、本地排序、快添日期与子任务不混传、上海时区跨日边界等。
- `npm --prefix web run build`：`vue-tsc --noEmit` 严格类型检查（`noUnusedLocals` 等开启）+ Vite `target: 'chrome78', cssTarget: 'chrome78'` 构建通过，产物为 `web/dist/index.html` 和 `assets/index-*.js`、`index-*.css`、`logo-*.svg`（全部同源，无 CDN、无 inline script/style）。
- **隔离 Chrome（本机 Google Chrome，Playwright 驱动，临时 profile，`--data-dir` 隔离 Qt 后端）端到端实测通过**：
  - 直接连真实 Qt `LocalWebServer` 和 `WebTaskApi`（不是 mock）：页面加载无 `pageerror`、无 console error，fragment 被清除；快添中文任务（POST 201）、正文编辑 `Ctrl+S`（PATCH 200）、`page.reload()` 后重开任务正文持久化一致。
  - 布局数值实测与 §5.1 一致；原始图标替换后逐页检查所有可见 `svg.icon use` 的 `getBBox().width` 非 0（无丢失/未定义图标）；验证普通任务不再误显示 `item-repeat` 循环图标（修了 `task.recurrence` 默认值是字符串 `'none'` 被当成 truthy 的 bug）、常态 `checkbox` 和鼠标悬停 `hover-checkbox` 切换正确。
  - 月历入口打开 42 格，点今天日期新增任务、点任务条打开详情；检查项新增、勾选、删除 API 全通；任务排序菜单可用；窄屏 390×810 下月历无横向溢出、详情变覆盖层可关闭。
  - **关闭该隔离 Chrome 所有页面后**，Qt 进程在没有浏览器通知权限的情况下，于提醒到期时弹出了原生置顶 `ReminderPopup`（测试探针断言 `isWindow() && isVisible() && WindowStaysOnTopHint` 后退出 0）。

### 6.3 Linux 侧已验证的范围（仅限 WSL 合成测试）

- `bash -n` 通过：`packaging/user-installer/*.sh`、`packaging/ci-build-legacy.sh`。
- WSL `Ubuntu-24.04`（普通用户 UID 1002）下运行 `bash packaging/user-installer/test.sh`（**不带压缩包参数的合成分支**）通过：中文/空格/特殊字符路径、缺 Web 资源拒绝、错误身份/架构拒绝、篡改哈希拒绝、危险目标/符号链接拒绝、空间不足、进程锁、升级重装、启动失败回滚、模拟最后改名失败回滚、卸载保留数据和无关快捷方式。
- `installer.cpp` 用本机 Windows Qt 5.12.8 MinGW 以 C++14 做过语法检查通过（**未在 Linux g++ 下编译链接**）。

### 6.4 明确尚未验证的

- Ubuntu 20.04 / Ubuntu 16.04 容器内的 CMake 编译、CTest、deb 打包、`user-installer/build.sh` 生成真实 tar.gz。
- `test.sh <真实tar.gz>`（真实 Linux GUI 安装器 Xvfb 启动、真实应用 X11 安装启动、覆盖升级、卸载）和 `test_autostart` 的 Linux 用例。
- GitHub Actions CI 全流程（未 push，未触发过 CI）。
- Chromium 78 或 Chromium 86 真实浏览器加载本应用（本机测的是新版 Chrome；代码按 `chrome78` target 构建，未做旧浏览器实跑）。本机 `.tools/chrome78-final/` 是之前遗留的 Windows Chrome profile 目录，不是 Chrome 78 可执行文件。
- 旧麒麟真机的安装器双击、浏览器兼容性、中文输入法（fcitx/ibus 与网页 input）、托盘、X11 窗口层级、飞腾 ARM64 表现。

### 6.5 本次接续新增结果（当前工作区）

- WebUI 新增设置入口与登录自启开关（隔离运行不读/不写真实自启）、完成/放弃/回收站撤销 Toast、同清单默认拖放排序、文件夹与清单外观、分区新建/改名/删除及任务分区分配。默认排序按旧模型先比较 `sortOrder`，再以创建时间倒序和 ID 打破并列。
- Windows 标准 `build-webui` 已重新全量编译；offscreen CTest 10/10、原生提醒测试、`test_webdesktop`、`test_webtaskapi` 17/17 均通过。Web Node 测试增至 20/20，严格类型检查和 Chrome 78 目标生产构建通过。
- 隔离 Chrome + 真实 Qt 后端已验收设置隔离状态、文件夹和清单外观、分区、撤销、HTML5 拖放及刷新后的持久顺序；无页面脚本/控制台错误或空图标。此结果仍是本机新版 Chrome，不是 Chromium 78/86 或麒麟真机。
- 安装器跨版本运行进程检测已改为检查 `versions/` 下全部受管程序（含 ` (deleted)` 后缀），新增旧版本运行时拒绝升级的合成回归；WSL Ubuntu-24.04 合成测试再次通过。Windows 部署和安装测试脚本新增 Web 首页与 JS/CSS 存在性断言，本地全新目录部署冒烟通过。
- Ubuntu 16.04/20.04 真实构建、Linux Autostart、真实 user-bundle 的 X11 安装/升级/卸载及 CI 仍未运行；本机没有可复用构建镜像，未获授权前没有拉取镜像或安装 apt 包。

---

## 7. 还要做什么（缺口、风险与建议顺序）

### 7.1 第一优先：把 Linux 构建与安装链真正跑通（在删旧代码前先有可靠反馈）

1. **跑一次完整 CI 或本地 Linux 容器构建**。当前分支还没 push；按规则先问用户是否允许 push 触发 CI，或在获得授权下载基础镜像后在本地 Docker 构建。
   - 重点盯 `packaging/user-installer/build.sh` 在 Ubuntu 16.04 GCC 5 下编译 `installer.cpp`（确认没用到 GCC 5 不支持的 C++14 边角语法或新头文件）。
   - 盯 `regular_tree` 对 `dpkg-deb -x` 解出的 bundle 目录的检查：bundle 里的 Qt `.so` 在 `packaging/build-deb.sh` 中是用 `cp -L` 实体拷贝的（脚本里有显式 `cp -L`），理论上是普通文件，但 `qt.conf`、插件目录、Qt 自带资源有没有符号链接必须实测一次，否则 `build.sh` 会在 `regular_tree` 处直接失败。
   - 盯 CI 新增的 `Offline user install...` 步骤（`--user 1000:1000 --network none`）：`/src` 是只读挂载，确认 `test.sh` 的 `readlink -e "$1"`、解包到 `/tmp` 后的路径权限检查（`transaction.sh` 检查父目录属主，容器内 `/tmp` 是 root 拥有的 `1777`，看 `transaction.sh` 第 19-34 行对 `/tmp` sticky bit 的判定是否已经覆盖——合成测试在本机 `/tmp` 通过了，但 Docker 的 `/tmp` 挂载选项需实测）能通过。
2. **跑 Linux 的 `test_autostart` 和完整 CTest**，确认新增 `Autostart.cpp` 在真实 Linux 上编译和行为正确（尤其双层 `Exec` 转义在中文/空格/`%` 路径下的表现）。
3. **Windows CI 打包检查**：`packaging/build-windows.ps1` 已用 `cmake --install` 到 StageDir，CMake 会把 `web/dist` 装到 StageDir 的 `web/`；Inno Setup `packaging/windows/*.iss` 用 `SourceDir\* recursesubdirs` 打包整个 StageDir，`test-windows.ps1` 会做安装启动冒烟。需在 CI 确认 Setup.exe 和便携 ZIP 解压后首次启动能正常拉起 `web/index.html`（`test-windows.ps1` 的冒烟若只测 `--smoke-test` 不会打开浏览器，建议在 `test-windows.ps1` 或专门检查里断言安装目录存在 `web/index.html` 和 assets js/css）。

### 7.2 用户级安装器的后续完善（策略待定项先问用户或按安全默认处理）

- **默认自启与数据目录共享风险**：`user-bundle` 和系统 deb 使用同一个应用数据目录（`~/.local/share/kylinlist`）和同一份 `QSettings`（除非用户设了 `KYLINLIST_DATA_DIR`）。
  - 如果两者都被设为登录自启，后启动的会因单实例锁退出（`SingleInstanceGuard`）并尝试唤醒已有实例，体验混乱。
  - `Settings::autostartInitialized()` 是共享键：若用户先装了 deb 并已落盘，再装 `user-bundle` 时默认自启初始化会被跳过。
  - 当前保守策略：`user-bundle` 不自动开默认自启；安装器有自己的 `X-KylinList-Managed=user-bundle` 自启文件管理逻辑，但需要 Web/原生设置界面给用户一个明确的开关（`Autostart` 类已支持，只缺 UI 开关和策略确认）。
- **跨版本运行进程检测已修复**：`transaction.sh` 不再只比较切换后的 `current`，而是识别 `/proc/*/exe` 指向 `$root/versions/*/lib/kylinlist/kylinlist` 的进程（兼容 ` (deleted)` 后缀），避免升级后漏掉旧版本进程。`test.sh` 已加入真实 ELF 启动旧版本后拒绝升级的合成回归；真实 Linux user-bundle 的对应流程仍待 CI。
- **用户安装版更新体验**：当前用户要升级需手动下载新 `user-bundle.tar.gz`、退出程序、双击安装器。后续可以做应用内“检查用户安装版更新”（独立更新清单 URL 或 manifest 中独立可选字段，不破坏旧客户端严格校验）+ 下载后校验 SHA256 + 调起新版安装器。`docs/updates.md` 也要同步说明 `user-bundle` 不走 v1 deb 清单。
- **真机摆渡与双击实测（用户执行，agent 提供步骤）**：FAT32/exFAT U 盘不保留 Linux 可执行位，直接解压 tar.gz 到 FAT32 分区会丢 `+x`。要在说明里写清：在麒麟本机 ext4 文件系统（如下载目录、桌面所在 home 分区）里用文件管理器右键解压，再从解压目录双击 `安装麒麟清单`；如果解压出来没有执行权限或麒麟安全中心拦截未信任程序，如实记录现象再针对性解决（例如 tar.gz 内再包一层保留权限的安装器、或提供带签名的包格式），不要要求用户长期依赖 `chmod +x` 和终端。

### 7.3 功能对齐缺口（WebUI 完全能用、可以删旧面板之前必须补齐）

对照 `docs/webui-desktop-plan.md` 的“完整交付检查”和旧 Qt 功能，当前 WebUI 只完成了核心任务链路，缺口如下（按建议实施顺序）：

1. **撤销与反馈（基础闭环已完成）**：Web 已有全局短时 Toast，悬停暂停计时；完成、放弃和移入回收站后用返回的最新 `revision` 发独立反向命令，成功才关闭提示，失败保留提示并显示错误。重复任务撤销完成继续由 `TaskStore` 处理下一实例。旧 `ToastIsland` 的最终删除仍需等全部迁移完成。
2. **数据层原子命令的 API 暴露**（`TaskStore` 大多已有现成方法，工作量主要在 HTTP 参数校验、revision/权限语义和前端拖拽交互）：
   - **手动排序与拖放（同清单基础已完成）**：Web 默认排序可拖放并调用 `/tasks/{id}/drop`，后端复用 `TaskStore::moveEntityForDrop` 原子落库，刷新保持顺序，且有 `test_webtaskapi` 与 Web 测试。当前只开放同清单、默认排序，固定不改日期和置顶；时间分区、置顶区、设父/脱离父级以及更多旧拖放落点仍待迁移。
   - **文件夹、分区与清单外观（基础闭环已完成）**：Web 已支持文件夹新建/改名/删除、清单归属、颜色与 emoji、分区新建/改名/删除及任务分区分配；删除只解除组织关系，不删除任务。`createFolderFromLists`、清单/文件夹拖放排序（`moveList`）及完整旧外观选择器仍待补齐。
   - **自定义智能清单与可见性**：`SmartListSettingsWidget.cpp`、`ViewSpec` 里的过滤/隐藏配置（旧测试 `smartListVisibilityModes`、`hiddenSmartListDoesNotBlockExplicitTaskNavigation`）。至少保证“隐藏某个智能清单入口不妨碍从托盘/提醒深链定位该任务”（`launch.ts` + `tasks.ts` 的 `launchId` 目前会切到 `list:<id>` 或特殊 scope，要测隐藏视图下的深链）。
   - **标签视图**：左导航按标签聚合（`IconData.gen.cpp` 有 `sidebar-tag` 图标）和标签筛选；目前只能在详情里编辑标签文本和全局搜索标签。
   - **移动任务到其他清单 / 转换任务与笔记 / 改变父任务**：`EntityCommands.cpp` 里有任务↔笔记转换、移动清单等组合逻辑（`convertedNoteClosesAndRestoresDesktopProjection` 测试了转换后桌面投影的关闭/恢复），Web API 尚未暴露转换命令。
   - **子任务树与折叠**：当前 `DetailPane` 只平铺直接子任务，`TaskPane` 只对 `task.parentId` 加 `.child` 左缩进，没有父子树折叠、拖拽改层级（`taskHierarchyGeometryAndCollapsing`）。
3. **Markdown 渲染与图片附件（较大块）**：
   - 现状：Web 详情正文只是 `textarea` + 插入标记，网页上看到的是原始 `**粗体**` 文本，不渲染排版；旧 Qt 用 `Markdown.cpp`（MD4C 0.5.2）+ `MarkdownEditor.cpp` 实现 WYSIWYG/预览和内部链接（`internalLinkParsingAndRendering`、`markdownInlineExtensionsRender`）。
   - 路线建议：Web 端引入**固定版本、可离线打包、构建期打进 bundle** 的轻量 Markdown 渲染器（需先向用户申请 npm 安装授权，禁用脚本/audit/fund），服务端或前端白名单净化 HTML，CSP 不允许 inline script；若要支持 `#` 内部任务链接或 `[[任务]]` 引用，对应 `EntityPicker.cpp` / `EntityHoverPreview.cpp` 的逻辑做 Web 版弹层。同时**不要给正文存储格式动手术**，必须与原生便签 `MarkdownEditor` 共用同一套 Markdown 文本，否则原生便签会显示乱码标记——这是双端共存期间最容易踩的坑！改 Web 编辑器后必须测“Web 写正文 → 原生便签正常渲染/编辑 → 原生便签保存 → Web 正常显示”双向 round-trip。
   - 附件：数据层有完整 `TaskStore` 附件接口和 `.klb` 附件帧备份（单文件 ≤2MB、SHA-256 校验、缩略图，`AttachmentWidget.cpp` 可参考）。Web API 目前没有附件上传/下载端点（`LocalWebServer` 当前要求写请求 body ≤1MiB 且 `Content-Type` 必须是 `application/json`，**不支持 multipart 上传**——要么新增 JSON base64 小包端点并调大对应限制到 ≥3MB，要么给特定附件路径放开受限二进制 body 并同样校验 Origin+Bearer+revision）。`img-src 'self'` CSP 已允许同源附件 URL，但仍需 Bearer 鉴权或一次性签名 URL（浏览器 `<img>` 标签不会带 `Authorization` 头！这是直接实现 `<img src="/api/...">` 会撞上的坑，建议用 `fetch` 带 Bearer 取 `blob:` 后转 `URL.createObjectURL`，并相应放行 CSP `img-src 'self' blob:`，注意先验证 Chrome 78）。
4. **活动日志（Activity Log）**：`TaskStore` 有 `m_journal` 活动事件（`exportBackup` 已导出 `m_repository.allEvents`），`ActivityLogDialog.cpp` 是旧展示窗口（在 fixtures 里）。Web API 没有暴露日志查询，需在 API 加分页/按任务过滤的只读接口 + Web 弹层。
5. **设置、备份恢复、统计、更新入口（自启基础已完成，其余待做）**：
   - Web 功能栏已有“设置”对话框和登录自启开关，后端通过注入的平台处理器调用 `Autostart`；隔离运行不读取真实状态并拒绝修改。路由、前端和隔离保护已测，**未触碰真实 Windows Run 键，Linux Autostart 也尚未实跑**。
   - 显示偏好、默认便签图层、智能清单可见性、Web 内备份/统计/更新入口仍未完成；统计、备份恢复和检查更新目前继续由托盘原生对话框承载。
6. **快捷键与可访问性对齐**：对照 `TaskPanel.cpp` 和旧测试（`Space` 完成所选任务、`Enter` 打开详情、方向键导航、搜索框快捷键、`Esc` 层级返回——注意有对话框/菜单打开时 `Esc` 先关浮层不要直接关掉整个详情草稿）。避免拦截浏览器 `Ctrl+N`/`Ctrl+W` 等保留组合键。
7. **原生便签与小组件 polish**：用户最初还提到便签 UI 需要打磨、桌面小组件要扩展。当前新增了 `TodayWidget`（今日任务小组件，含逾期/置顶/定时、快添、双击打开 Web 详情、跨天刷新，5 项测试通过），便签仍是原有 `NoteWidget`（符合“原生便签保留”的方向）。这部分可在 Web 主面板对齐后按 `AGENTS.md` 原生自绘规则单独迭代。

### 7.4 数据安全与生命周期细节（建议尽早补）

- **退出/更新安装与网页未保存草稿**：`KylinListApp::prepareForExit()` 目前只 `m_notes->flushAll()` 和 `m_store->endAllSessions()`，**不知道浏览器标签页里是否有正在防抖（800ms 内）或冲突未解的草稿**。原生更新安装前弹窗已改成提示用户先保存网页草稿，但用户点确定后并没有技术手段强制浏览器先落盘。改进方向：后端进入“准备退出/更新”状态时通过短轮询标志或 SSE/轮询响应头让网页先自动 `flush()`，或在退出确认框明确告知“未同步的网页草稿不会自动保存”，不要假装已经完全解决。
- **恢复备份后的旧页面体验**：安全上已通过 `rotateSession()` 防住旧数据写入（旧页面收到 401 进入 `expired` 态）。可以进一步优化 `expired` 页面文案为“数据已恢复或会话已更新，请从托盘重新打开（或重新登录）”，避免用户对着只读旧数据困惑。
- **无浏览器环境启动**：`KylinListApp::init` 在非隐藏启动时直接 `openTask()`；若系统没装默认浏览器或 `xdg-open` 失败，只弹一个 QMessageBox，程序留在托盘运行（合理，原生提醒和便签仍可用）。Linux 下 `xdg-open` 用 `startDetached` 只确认进程拉起来了，若 `xdg-open` 随后退出码非 0 用户看不到提示。可在启动时或安装时做浏览器预检提示，但不要写死某一个浏览器路径（现场是 Chromium 系）。
- **备份恢复与原生窗口并发**：`importBackup` 已做 `m_restoring=true`、停 `ReminderScheduler`、关闭提醒弹窗、`m_notes->setRestoreFrozen(true)`、成功后 `closeAllForRestore()` + `m_notes->setRestoreFrozen(false)` + `m_reminders->reset(); start()` + `m_web->rotateSession()`。`test_ui` 的 `applicationRestoreCoordinatesEditorsAndReminders` 和 `test_webdesktop` 已覆盖核心路径，改动这段时保持测试通过。
- **便签草稿与 Web 写入顺序**：HTTP handler 对非 GET 请求统一先调 `m_notes->flushAll()`，失败返回 409 中文提示。这保护了原生便签未保存内容不被 Web 旧 revision 覆盖。反过来，Web 保存后原生便签通过 `TaskStore::taskChanged` 信号刷新（`test_webdesktop` 已验证双向一致）。注意：如果用户在原生便签和网页里**同时**编辑同一任务正文，后写的一方会按 TaskStore 规则合并或触发 Web 409；`NoteWidget` 自己的脏状态合并策略沿用原有逻辑。

### 7.5 物理删除旧主面板（功能对齐并迁移测试之后才能做）

当前 CMake 把 29 个旧面板专属 `.cpp` 编进 `kylinlist_ui_fixtures` 静态库，**只有 `test_ui` 链接它**；正式程序 `kylinlist.exe` 和 `kylinlist_ui` 已经完全不含它们（链接已通过证明生产代码无反向依赖）。

这 29 个文件（`.h` 同名在 `src/ui/`）是：
`ActivityLogDialog`, `TaskListModel`, `TaskListView`, `TaskDelegate`, `TaskDateController`, `ListAppearance`, `GlyphButton`, `NavigationListWidget`, `SidebarSectionHeader`, `SmartListSettingsWidget`, `ModalDialog`, `PopupMenu`, `MenuComboBox`, `ListEditorDialog`, `FolderEditorDialog`, `ColorPickerPopup`, `EmojiPickerPopup`, `SettingsDialog`, `TaskDetailWidget`, `DisplaySettingsDialog`, `TaskPanel`, `EntityCommands`, `DatePickerPopup`, `DetailPopups`, `FormatToolbar`, `WindowChrome`, `ToastIsland`, `WorkspaceSurface`, `WindowBorderOverlay`。

**保留在 `kylinlist_ui` 里的原生 UI（不要误删）**：`NoteWidget`、`TitleBar`、`ResizeGrip`、`ColorTheme`、`NoteChecklist`、`AttachmentWidget`、`MarkdownEditor`、`Markdown`、`EntityPicker`、`EntityHoverPreview`、`ReminderPopup`、`UpdateDialog`、`StatsDialog`、`AppIcons`、`AppToolTip`、`AppStyle`、`design/*`、`TodayWidget`（另有 `EntityPicker` 依赖 `EntityHoverPreview`）。注意：`EntityPicker` / `EntityHoverPreview` 等留在 `kylinlist_ui` 的文件如果 `#include` 了 fixtures 里的头文件（如 `PopupMenu.h`），编译 `kylinlist_ui` 时因 `src/ui/` 在头文件搜索路径里不会报错，且 `test_ui` 链接了 fixtures 会掩盖未定义符号；而正式 `kylinlist.exe` 目前链接 `kylinlist_ui` 不链 fixtures 已通过，说明正式用到的符号链是闭合的，但未被正式程序拉入链接的静态库成员可能藏着对 fixtures 的引用。

`tests/tst_ui.cpp` 用例迁移指引（按测试函数名对照，不要按行号）：

- **纯领域 / Markdown / ViewSpec / 格式化测试，应迁到 `test_tasks`（core）或 Web 端 Node 测试，不依赖旧面板控件**：
  `markdownFormattingAndSafety`、`markdownInlineExtensionsRender(_data)`、`markdownInlineExtensionsRejectOtherHtml(_data)`、`markdownNewFormatsPersistAndUndo(_data)`、`markdownBlocksKeepIndependentFonts`、`markdownRenderedReselectionPreservesLiteralSource`、`internalLinkParsingAndRendering`、`filtersUseShanghaiCalendarAndSearch`、`filtersUseShanghaiDatesAcrossUtcBoundary`、`viewSpecNotesStayOutOfTaskScopes`、`viewSpecSectionsOrderingAndArchives`、`shanghai0030DetailInputIsHostTimeZoneIndependent`、`iconSystemResolvesEverySemanticIcon`、`iconKeepsSourceAspectRatio`、`iconPaintHonorsRequestedColor`、`bundledEmojiFontLoadsWithoutSystemEmoji`。
- **业务/数据持久化与原生窗口协调，应迁到 `WebTaskApi` / `test_webdesktop` / `test_tasks`（用 TaskStore 或 HTTP 驱动）**：
  `quickAddAndDetailPersistWithoutLosingPresentation`、`organizationNavigationAndQuickAddKind`、`folderViewAggregatesAndQuickAdds`、`folderMergeDialogCancellationAndAcceptance`、`hiddenSmartListDoesNotBlockExplicitTaskNavigation`、`dateControllerTargetsOnlyItsEntity`、`datePickerQuickActionsAndDateOnlyModes`、`dateControllerStoresDateOnlyAndExplicitMidnight`、`dirtyDesktopNoteSurvivesListArchiveAndDeletion`、`taskHierarchyGeometryAndCollapsing`（业务层级部分）、`taskViewDropCommands`、`entityContextMenuMatchesWebGeometry`（菜单命令语义部分）、`taskContextMenuAddsSubtask`、`taskRowDelegateMetaActions`（操作语义部分）、`desktopProjectionUsesSameTaskAndCloseOnlyCloses`、`convertedNoteClosesAndRestoresDesktopProjection`、`abandonedTaskLeavesActiveViewsAndDesktop`、`noteResizeAndAttachmentPreview`（附件业务部分）、`detailChecklistCommandsRevealInputAndGrowWithoutInnerScroll`（命令部分）、`detailHeaderCommandsPersistWithoutSteadySaveLabel`、`detailDateChipUsesShanghaiDateAndActiveStatus`、`noteActivityAutosaveFlushAndClose`、`updateDraftProtection`（改为验证 Web 端草稿保护与服务端 409）。
- **原生窗口、托盘、弹窗自身测试，应保留但去掉对 `TaskPanel` 的依赖**：
  `reminderPopupSnoozeUsesExactReminderUuid`（已直接测原生弹窗，不依赖面板）、`backgroundReminderIsIndependentOfBrowser`（新增，保留；`UiTest::init()` 只建临时目录和 `TaskStore`，不构造 `TaskPanel`，这条测试已确认纯后端无面板运行）、`applicationRestoreCoordinatesEditorsAndReminders`（已核对 `tests/tst_ui.cpp:4245` 实现：只用 `m_store` 和隐藏 `KylinListApp`，不构造面板，保留）、`nativePopupWindowsDisableSystemShadow`、`nativeWindowResizeAndHitTesting`（若测的是 `WindowChrome` 则可随旧面板删，因为原生无边框主窗口不再需要）、`noteResizeAndAttachmentPreview` 的原生窗口部分、`documentPreviewSignalsCrossListsAndHover` / `entityPickerSearchAndReferenceInsertion`（测 `EntityPicker`/`EntityHoverPreview`，保留但移到不依赖 fixtures 的测试文件如 `tst_nativewidgets.cpp`）。
- **纯属旧面板自绘布局/几何/窗口边框的测试，随旧面板一起删除**：
  `workspaceUsesFourColumnsAndNoPermanentStatusBar`、`nativeWindowDecorationRestore`、`resizeAreasDragAllWindowEdges`、`detailRedocksAfterWindowEdgeDrag`、`workspaceHeaderAlignmentAndSidebarIcons`、`workspaceMenuOmitsViewsAndUsesRealActions`、`taskDisplayOptionsFilterAndExpandRows`、`displaySettingsDialogMatchesWebOptions`、`responsiveColumnsAndOverlayDetail`（Web 响应式另有浏览器测试）、`toastIslandSupportsUndoAndHoverLifetime` / `taskStatusToastRestoresPreviousState`（先把撤销行为迁到 Web 再删）、`organizationNavigationAndQuickAddKind` 的纯面板部分、`popupMenuPreservesActionsAndShadow`、`overlayDetailShowsCloseCompletionAndParentLink`、`appToolTipCompactAndContextual`、`smartListVisibilityModes`（先把隐藏逻辑迁到 ViewSpec/Web 再删）、`listEmojiGlyphPainting`、`pinnedSectionHeaderShowsPinIcon`、`taskDateAreaShowsPointingHandCursor`、`sectionHeadersShareTypography`、`sectionHeaderToggleCollapsesRows`、`folderDisclosureCollapsesLists`、`navigationGeometryAndFolderTypography`、`listSectionDisclosureCollapsesOrganization`、`sidebarSectionHeaderUsesOrdinaryRowHover`、`rowStatesUseSoftBackgroundsWithoutBorders`、`workspaceColumnsUseOwnBackgroundTokens`、`windowShadowRemovedInDarkTheme`、`subtaskDisclosureUsesSectionTriangleStyle`、`navigationListShowsColorDotAndStableIcon`、`listAppearanceAndArchiveNavigation`、`navigationDividersAndContinuousListColors`、`listEditorAndAppearancePickers`、`datePickerDayButtonsFitTwoDigitLabels`、`detailShortBodyKeepsChecklistAndAttachmentsAdjacent`、`detailLongDocumentUsesOneScrollAtNarrowWidth`、`detailInfoPopupShowsRenderedLiveStatisticsAndEntityDates`、`detailListSearchMovesByUuidAndPreservesEditingSession`（先迁数据逻辑）、`newChecklistItemKeepsIdentityForDoneEvent`（先迁 API 测试，确认检查项事件回传用稳定 ID 不串行）、`detailActivitySessionBoundariesAndDialog`（先把 session 边界语义迁到 API）、`organizationDragVisualPreview`、`visualPreview`、`taskListModelSectionsAndNoteRoles`、`navigationDropTargets`。
  - 检查 `tests/tst_ui.cpp` 顶部的 fixture helper（`createPanel` 之类）和 `updateDialogShowsAccumulatedNotesAndPostpone`、`updateSettingsRestoreDefaultServer`、`statsDialogShowsOnlyLocalSummary`：后三个只测 `UpdateDialog`/`StatsDialog`，不依赖旧面板的话应保留并移到链接 `kylinlist_ui`（不链 fixtures）的目标里。
- 删除时同步清理：CMake 中 `kylinlist_ui_fixtures` 整段、`foreach` 里 `ui` 的特殊链接分支；`src/ui/` 下这 29 组 `.h/.cpp`（**先 grep 全仓库确认没有非 fixtures 文件引用它们**，包括 `src/ui/design/QssBuilder.cpp`、`AppStyle` 或 QRC 资源）；旧面板专用 QSS 片段（注意 `QssBuilder` 可能同时服务 `NoteWidget`/`ReminderPopup`，只删旧面板选择器）；`QssBuilder`/`ThemeManager` 中专用的旧尺寸令牌（如 `WorkspaceGeometry` 若仅旧面板用）；最后更新 `docs/ui-design.md`（目前仍描述旧原生四栏面板）和 `README.md` 截图/功能说明。

---

## 8. 开发环境操作手册与踩过的坑（本机 Windows 直接可用）

### 8.1 本机工具路径（全部已在仓库 `.tools` 下，不要重新下载）

- Qt 5.12.8：`C:\Users\huaye\Documents\GitHub\kylinnote\.tools\Qt\5.12.8\mingw73_64`
- MinGW 7.3：`...\.tools\Qt\Tools\mingw730_64`
- CMake：`...\.tools\cmake\bin\cmake.exe`；Ninja：`...\.tools\bin\ninja.exe`（在 PowerShell 里直接运行 `.tools\bin\ninja.exe` 若报奇怪错误，可用 `cmake --build` 代替，CMake 会自动找到 ninja）。
- 系统 Python 3.11 带 `playwright` 和 `PIL`；Node `v22.23.4`，npm `11.7.0`；已装 Google Chrome（Playwright 用 `executable_path: LOCALAPPDATA/Google/Chrome/Application/chrome.exe` 指定）。
- Docker Desktop 已安装，本次会话期间启动过一次；**当时本地没有可直接复用的 Ubuntu 16.04/20.04 已装依赖构建镜像缓存**（构建前自己 `docker image ls` 再确认，别假设有）。WSL 有两个发行版：
  - `Ubuntu`：root 身份，只有 `dpkg-deb`，没有 `g++/cmake/qmake/ninja/xvfb-run`。
  - `Ubuntu-24.04`：默认用户 UID 1002（非 root），同样没有 g++/Qt 开发环境，但有 bash/dpkg-deb，**可以直接跑 `bash packaging/user-installer/test.sh` 合成分支**。

### 8.2 Windows 构建与测试的标准命令（Git Bash）

**最大的坑（已经踩过并定位）**：之前手动跑 `ctest` 把 MinGW `bin` 放在 Qt `bin` 前面，且没设 `QT_PLUGIN_PATH` / `QT_QPA_PLATFORM_PLUGIN_PATH`，导致测试进程启动时弹出 Windows 模态对话框“**This application failed to start because no Qt platform plugin could be initialized**”。CTest 捕获不到弹窗，进程一直挂起直到 180 秒超时（`updates`、`todaywidget` 都因此超时过，甚至 `test_updates` 显示的 `MainWindowTitle` 就是对话框标题 `test_updates`）。`packaging/build-windows.ps1` 的标准做法是把 `$QtRoot/bin` 放在 PATH **最前面**，并显式设置两个插件环境变量。务必用下面这套环境：

```bash
export PATH="$PWD/.tools/Qt/5.12.8/mingw73_64/bin:$PWD/.tools/Qt/Tools/mingw730_64/bin:$PWD/.tools/cmake/bin:$PATH"
export QT_PLUGIN_PATH="$PWD/.tools/Qt/5.12.8/mingw73_64/plugins"
export QT_QPA_PLATFORM_PLUGIN_PATH="$PWD/.tools/Qt/5.12.8/mingw73_64/plugins/platforms"
export QT_FORCE_STDERR_LOGGING=1

# 第一次或改过 CMake 后先 configure（要求 web/dist/index.html 已存在）
npm --prefix web ci --ignore-scripts --no-audit --no-fund   # node_modules 已装好时可跳过
npm --prefix web test
npm --prefix web run build
cmake -G Ninja -S . -B build-webui \
  -DCMAKE_PREFIX_PATH="$PWD/.tools/Qt/5.12.8/mingw73_64" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-webui --parallel 6

# CI 同款 offscreen CTest（默认 ENVIRONMENT 由 CMake 注入 QT_QPA_PLATFORM=offscreen）
ctest --test-dir build-webui --output-on-failure

# 涉及真实窗口置顶、阴影、setMask/原生合成的测试，另跑原生平台：
QT_QPA_PLATFORM=windows build-webui/bin/test_ui.exe backgroundReminderIsIndependentOfBrowser -o -,txt
QT_QPA_PLATFORM=windows build-webui/bin/test_webdesktop.exe -o -,txt
QT_QPA_PLATFORM=windows build-webui/bin/test_webtaskapi.exe -o -,txt

# WSL 合成安装器测试
wsl.exe -d Ubuntu-24.04 -- bash -c 'bash packaging/user-installer/test.sh'
```

注意：
- 若 bash 脚本改了但后台还有 `test_*.exe` 或 `kylinlist.exe` 在跑，链接会失败（Windows 锁 exe）。先检查 `powershell.exe -NoProfile -Command "Get-Process kylinlist,test_* -ErrorAction SilentlyContinue"`，只结束自己启动的测试进程，不要动用户的其他进程（`ChromeAgent` 是桌面客户端自身的组件，不要动）。
- `build-webui/bin` 下的 `install-info.json` 不存在时，启动日志会打一条 `QWARN: Update identity: "未找到安装身份文件 ..."`，这是开发构建的正常现象，不是测试失败。
- 修改 C++ 测试文件的 slot 函数后，若 `-functions` 列表没出现新函数，重跑一次 `cmake --build` 确保 AUTOMOC 重新生成（之前子代理遇到过 moc 与源码写入时序重叠）。

### 8.3 如何做“真实浏览器 + 真实 Qt 后端”的安全联调（本次用的方法）

本次没有用模拟后端糊弄验收，而是在 `.tools/web-qt-probe.py`（位于已忽略的 `.tools/`，未提交；下面说明原理，下一个 agent 可按需重建）做了临时探针：

1. 写一个约 40 行的临时 C++ `main`（放系统临时目录，不要放仓库源码里）：设 `KYLINLIST_DATA_DIR` 为临时目录、隔离 `QSettings`，`kl::AppStyle::apply(a)` 后构造 `kl::KylinListApp` 并 `init(&err, /*startHidden=*/true, /*isolatedRun=*/true)`；从 `findChild<kl::LocalWebServer*>()->launchUrl()` 取启动 URL，**只写进管道 stdout 第一行**（不打印到终端日志），并启动一个 QTimer 检查是否出现了可见、置顶、`WindowStaysOnTopHint` 的 `ReminderPopup` 窗口。
2. 用本机 g++ 编译链接 `build-webui/libkylinlist_ui.a`、`libkylinlist_core.a`、`libkylinlist_md4c.a` 及 Qt5 库（链接顺序参考 `.tools/bin/ninja.exe -C build-webui -t commands kylinlist` 输出的最后一条链接命令，含 `-luser32 -lgdi32 -lshell32 -lole32`）。
3. Python 脚本启动该探针进程，从管道首行私密读取 launch URL（含 fragment token），用 Playwright 启动全新的无头或有头 Chrome（独立临时 profile，`page.route` 拦截只允许访问 `127.0.0.1:<本次端口>`，其余请求全部 abort 防止意外外联），完成页面操作后 **`chrome.close()` 关闭整个浏览器**，继续读探针 stdout 等待 `native-window` 信号，确认无浏览器时原生提醒独立弹出。
4. 全程不碰用户真实的 Dida365 标签页、不碰真实数据库。这个方法非常适合后续做 Markdown round-trip、附件、拖放、快捷键、设置页的端到端验收。

---

## 9. 建议的下一步路线图（供主 agent 排期）

1. **先跑通 Linux 构建与 CI 反馈**（§7.1），把用户级安装器真实 tar.gz、Linux `Autostart`、Windows 打包里 `web/` 的存在性验出来，修掉所有 Linux 编译/测试问题。
2. **补最影响日常使用的缺口**：普通设置与自启开关入口（消除功能回退）→ 撤销 Toast → 拖放/手动排序与文件夹/分区/清单外观 → 标签视图与移动/转换 → Markdown 渲染（与原生便签共用文本格式、双向 round-trip 实测）与附件 → 活动日志 → Web 内备份/统计/更新入口（§7.3）。
3. **补齐安全与生命周期边角**（§7.4）和安装器细节（§7.2），把网页快捷键和细节交互对照 `be520b8` 的旧 Qt 源码逐项过一遍，界面继续以滴答网页版实测为准、图标只用 `IconData.gen.cpp` 原素材。
4. **按 §7.5 迁移测试、物理删除 29 个旧面板源码和 `kylinlist_ui_fixtures`**，同步清理 QSS、文档和 README 截图/说明；全量 CTest（offscreen + 原生平台）、前端测试、真实浏览器联动、Linux 双基线 CI 全绿。
5. **交给用户在旧麒麟真机做离线安装与使用验收**（先备份原有数据；用 home 分区 ext4 目录解压 `user-bundle.tar.gz` 双击 `安装麒麟清单`；核对默认浏览器 Chromium 86 下页面、中文输入法、提醒弹窗在关闭浏览器后独立置顶弹出、原生便签、开机自启与卸载保留数据），再请用户确认合并与打 tag 发布。未经用户允许不 push、不合并、不发 Release。

---

## 10. 附录：可直接复制给下一个 agent 的交接提示词

见同目录 [`webui-desktop-next-prompt.md`](webui-desktop-next-prompt.md)（与本文同一次提交），也可以直接用下面这段（内容一致）：

```text
请接手麒麟清单（KylinList）的 WebUI 重构，继续在这个仓库工作。
仓库路径：C:\Users\huaye\Documents\GitHub\kylinnote
工作分支：refactor/webui-desktop（已在该分支上，先 git status 和 git log -1 确认；不要切回 main 直接改，不要动未跟踪文件 NUL）

开始前先完整阅读：
1. 根目录 AGENTS.md（项目兼容性约束 + Qt Widgets 自绘 8 条硬规则）
2. docs/webui-desktop-handoff.md（本次交接文档：背景、已定决策与原因、架构细节、已验证结果、未完成清单、测试迁移表、环境踩坑手册，最重要）
3. docs/webui-desktop-plan.md、docs/kylin-development-workflow.md、docs/building.md 中 WebUI 部分、README.md 顶部说明

核心目标与已定方向（不要重开争论，除非我明确改主意）：
- 最终主界面只有系统默认浏览器打开的本地 WebUI（Vue 3 + TS + Pinia + Vite，纯离线静态资源 + 本机 127.0.0.1 动态端口回环 HTTP API）。不用 Electron/Tauri/WebEngine/QML/Go/第二数据库，目标机不需要 Node/npm/联网。
- C++14 / Qt 5.12.8 常驻进程持有唯一 TaskStore/SQLite、托盘、ReminderScheduler。桌面便签、桌面小组件（TodayWidget 及后续小组件）、提醒弹窗必须保留真实原生 Qt Widgets 顶层窗口。特别提醒：关闭所有浏览器、无浏览器通知权限时，也必须弹出置顶原生 ReminderPopup（可完成、按提醒 UUID 稍后、关闭不改任务、点标题打开该任务 Web 详情）。
- 没有过渡期，不发布双界面版本，不保留原生主面板回退。必须等 WebUI 功能完全对齐并迁移测试后，物理删除旧主面板 29 个源码单元和 kylinlist_ui_fixtures。现在只是阶段性状态，不是成品。
- 界面细节以滴答清单网页版实测为准，原 Qt 主界面源码（可用 git show be520b8:<文件> 查看）补细节。
- 图标必须尊重并复用项目原始图标库 src/ui/icons/IconData.gen.cpp（Web 端通过 web/icon-sprite.mjs + web/src/icons.ts 构建期提取），禁止手画简化替代图标，注意严格 CSP 不允许内联 <style>。
- Linux 保留系统 Qt 小包（Ubuntu 20.04）和 bundle（Ubuntu 16.04，glibc 2.23）两种 deb 及现有 CI/Release 检查；同时提供自有用户级离线图形安装器（packaging/user-installer/ 产出的 *_user-bundle.tar.gz，中文 ELF“安装麒麟清单”，装到 ~/.local/opt/kylinlist，不用 root/dpkg，卸载保留数据）。

安全与边界（必须遵守）：
- 测试只用临时数据目录（KYLINLIST_DATA_DIR / QTemporaryDir + 隔离 QSettings），绝不读写真实用户数据库或真实自启，绝不自动上报统计。不打印 token，不把启动 URL 的 token 写进日志。
- 未经我许可：不安装新系统工具/下载新 Docker 镜像或 apt 包、不改系统软件源、不向外部发送代码/数据/机器报告。npm 仅限 web/ 项目内安装且带 --ignore-scripts --no-audit --no-fund，新增依赖前问我。
- 不读取我的任何滴答账号凭据/任务正文。应用验收用本地合成数据。
- 提交前先问我（本次交接 commit 是我明确要求做的）；不 push、不合并、不打 tag。Windows CTest 务必按交接文档 §8.2 设置 Qt bin 在 PATH 最前并设置 QT_PLUGIN_PATH / QT_QPA_PLATFORM_PLUGIN_PATH，否则会弹“no Qt platform plugin”模态框把测试挂起到超时。

当前实际进度与验证情况（如实理解）：
- Windows 本地全量编译、CTest 10/10（offscreen）、原生 QT_QPA_PLATFORM=windows 的提醒/联动测试、Web 15 个 Node 测试、真实隔离 Chrome 连真实 Qt 后端（增改任务、图标、月历、检查项、关闭浏览器后原生提醒弹出）均已通过。WSL Ubuntu-24.04 下安装器合成分支 test.sh 通过。
- 但是：Ubuntu 16.04/20.04 容器构建、CI、真实 user-bundle.tar.gz 的 Linux GUI 安装/升级/卸载、Linux Autostart 测试都还没真正跑过；Chromium 78/86 和旧麒麟/飞腾 ARM64 真机都没测过。
- 功能缺口还很多：普通设置/自启开关入口（现在在托盘和网页都摸不到设置，属回退）、撤销 Toast、拖放与持久排序、文件夹/分区/清单外观、标签视图、移动/转换/子任务树、Markdown 渲染（必须与原生便签共用文本格式并做双向 round-trip 测试）与附件（注意 <img> 不带 Bearer 和 1MiB JSON body 限制）、活动日志、Web 内备份/统计/更新入口。另有 prepareForExit 感知不到网页未保存草稿、user-bundle 默认自启与 deb 共享设置冲突等已知项，详见交接文档 §7。

请按这个顺序推进，先告诉我你的执行计划，然后直接开始做第一批：
1. 先核验现状：git status、确认无遗留测试进程，按交接文档 §8.2 跑通 Windows 构建与相关测试基线。
2. 优先把 Linux 构建与安装链在真实 Linux 环境跑起来验证（本地 Docker 若需拉取基础镜像先问我授权；否则给出需要我 push 触发 CI 的清单并先把能在本地静态审查出的问题修掉）。重点检查 user-installer/build.sh 在 GCC 5 / Ubuntu 16.04 下编译 installer.cpp、regular_tree 对解包 bundle 的检查、transaction.sh 跨版本运行进程检测、CI 中 test.sh <tar.gz> 在 --user 1000:1000 --network none 下能否通过。
3. 然后按交接文档 §7.3 优先级补 WebUI 功能（先做设置/自启开关入口、撤销、拖放排序/文件夹分区，注意 TaskStore 已有原子方法尽量复用并补 test_webtaskapi 与 Web 测试）。
每完成一个阶段跑对应测试，如实汇报“已写/已编译/已测试/未验证”的边界，不要声称真机已验收。
```
