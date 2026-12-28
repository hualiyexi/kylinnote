# 麒麟清单 WebUI 重构交接文档

> **历史交接文档（2026-12-28 标记）**：本文记录更名前“麒麟清单 / KylinList”WebUI 重构阶段的交接快照。其中的产品名、分支名、双容器构建路线（Ubuntu 20.04 系统 Qt + Ubuntu 16.04 源码 Qt bundle）、`_bundle.deb`、测试计数与给 agent 的指令都属于当时状态，**不作为当前要求，也不应被照抄执行**。当前约束见根目录 `AGENTS.md`；当前构建路线（Xenial 单次构建）见 `building.md` 与 `kylin-development-workflow.md`；更名迁移见 `README.md`。下文正文保持原样，仅供追溯。

更新日期：2026-12-27。当前已推送基线为 `226896a`；§6.6–§6.17 记录此前阶段，§6.18 记录未提交的清单多视图、任务树与紧凑便签改动，§6.19 记录删除时间线、旧偏好兼容以及看板独占工作区与浮卡详情。早期章节中的分支名和测试计数是当时的交接快照。

> **当前状态**：`main` 与 `v1.3.0` 标签已按此前授权推送，标签当前指向 `226896a`；第二次标签流水线的两套 Linux 构建、安装/升级/卸载已通过，但 Windows 既有 `ui` 测试失败后发布步骤跳过，**正式 Release 尚未创建**。当前工作区另有附件真实后缀、详情结构化 Markdown、标签、子任务弹窗和行内对齐改动，均未提交、未推送、未重打标签。主面板由系统默认浏览器打开本地 Vue 3 WebUI，SQLite、提醒调度、桌面便签、桌面小组件和置顶提醒弹窗仍在原 Qt 常驻进程里。旧主面板仍在 `kylinlist_ui_fixtures` 里供旧测试链接，尚未物理删除；便签复用的独立格式与弹层组件编入正式原生 UI 目标。Linux 构建、CI 和用户级安装包在真实 Linux/麒麟上的执行仍以 CI/用户实机结果为准。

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
- **主线数据库迁移**：schema 11 支持主线 v5–v9 逐级事务升级，保留任务、顺序、纸色和便签尺寸；仅在末步添加独立 `pinned_order` 并扩展纸色范围。旧分支占用的 schema 10 不兼容，拒开且不修改文件。备份写 v6，继续读取 v2–v5。迁移与回滚使用合成历史库测试。
- **绝不泄露启动凭据**：URL fragment 里的 `token` 是 256 位随机值。不打印到 stdout/stderr/日志/测试输出，不放查询串或 Cookie。测试里需要用时从 `launchUrl().fragment()` 解析并放 `Authorization: Bearer` 头。
- **滴答参考范围**：前次只读测量的临时浏览器已关闭。本轮另获准在 `ZCode 对齐测试（合成任务）` 清单中使用合成任务验证树与看板（当时还包括后来已删除的时间线），不编辑真实任务；参考素材只留本机。麒麟清单验收同样使用隔离设置和合成数据。
- **安装与外发授权**：未经用户明确许可，不安装系统工具、不改系统软件源、不向外部发送源码/二进制/机器信息/报告。用户已批准的 npm 授权范围**仅限** `web/` 项目内依赖安装，且必须带 `--ignore-scripts --no-audit --no-fund`，不全局安装。下载新 Docker 基础镜像、apt 包、其他工具前要先问用户。
- **Git**：当前工作分支是 `main`；commit/push/PR 仍需用户当次明确指示。仓库根目录有一个未跟踪文件 `NUL`（本次工作之前就存在），**绝对不要碰它、不要 `git add -A` 把它加进去**，提交时显式指定路径或用 `git add -u` 加显式新文件。此前已按用户要求做过阶段性 commit 和合并推送；本轮新改动尚未提交或推送。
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
    ├── TodayWidget (单个原生桌面小组件窗口，标题下拉切换清单)
    └── TrayController (托盘菜单：打开主界面、新建任务、桌面小组件、显示/隐藏便签、统计、备份、恢复、检查更新、退出)
```

### 4.1 `LocalWebServer`（`src/localweb/`）

- Qt 5.12 没有公开 HTTP 服务端 API，因此用 `QTcpServer`/`QTcpSocket` 自己实现了受限 HTTP/1.1 子集（不引第三方依赖，保证老基线能编译）。
- 安全模型：
  - 只监听 `QHostAddress::LocalHost`（127.0.0.1），`NoProxy`，最多 16 个并发连接，每连接 5 秒绝对超时，头最大 16 KiB，普通请求体最大 1 MiB，单静态资源最大 16 MiB；精确附件上传路由单独允许 1 字节至 2 MiB 的原始二进制 body。
  - `Host` 必须精确等于 `127.0.0.1:<port>`；拒绝重复头、折行、Transfer-Encoding、Upgrade、Expect；非 GET 仅允许 API 路径的 POST/PATCH/PUT/DELETE。
  - 写请求和带 `Origin` 的请求必须 `Origin: http://127.0.0.1:<port>`；`Sec-Fetch-Site` 若非空只能是 `same-origin` 或 `none`（拒绝跨站 `cross-site` 和 `Origin: null`）。前端 `fetch` 显式设了 `referrerPolicy: 'same-origin'`，所以同源请求 Origin 正常。
  - API 必须 `Authorization: Bearer <token>`（查询串 `?token=` 和 Cookie 明确无效，有测试覆盖）。
  - 唯一二进制例外是 `POST /api/v1/tasks/{taskId}/attachments`：仅接受 `application/octet-stream`，`X-KylinList-File-Name` 为 UTF-8 原始文件名的标准 Base64，`X-KylinList-Revision` 为十进制字符串 revision。传输层只负责精确路由、头长度与有界读取；业务层严格重编码校验 Base64/UTF-8、文件名和 revision。其他 API 继续保持 JSON 与 1 MiB 上限，不实现 multipart。
  - 静态文件只允许 `/`、`/index.html` 和 `/assets/` 下的白名单扩展名（js/css/svg/png/webp/jpg/jpeg/woff2/woff/ttf），拒绝 `.map`、数据库文件、符号链接和逃逸路径。
  - 响应头：`Cache-Control: no-store`、`X-Content-Type-Options: nosniff`、`X-Frame-Options: DENY`、`Referrer-Policy: no-referrer`、严格 CSP（`default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' blob:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'`）。**注意：因为 CSP 禁止 inline style，图标里的 `<style>` 标签必须剥掉改写成 SVG 属性，`icon-sprite.mjs` 已经处理了 `more` 图标。**
- **会话轮换 `rotateSession()`（本次收尾新增）**：`importBackup` 成功覆盖数据库后立即轮换 token。原因：恢复后的备份可能包含与恢复前相同 ID、相同 revision 的任务，旧标签页如果还能写，会把旧草稿覆盖到恢复后的数据上。另外修复了一个真实 bug：如果请求头已通过旧 token 校验、body 还在分段上传途中发生了轮换，原逻辑会在中途直接 401 并带未读完 body 关闭 socket，导致 Qt 客户端收到连接重置（状态码 0）而不是 401；现在先把有界请求体读完，再检查 `authenticatedSession == token` 返回 401。已用 `test_localweb` 单测和 `test_webdesktop` 连续 15 次复跑验证稳定。
- 前端收到 401/403 会把 `expired` 置为 true，提示“连接已失效，请从托盘重新打开麒麟清单”。恢复备份后旧页面就是这样安全失效的，不会串写。

### 4.2 `WebTaskApi`（`src/app/WebTaskApi.h/.cpp`）

所有写入都带十进制字符串 `revision`（后端 `Entity` 不存 revision，存在 `StoredEntity` 里，因此给 `TaskStore` 新增了 `entityRevisions()` 返回 `QHash<QString, qint64>`）。版本不匹配返回 409，错误信息为中文且不泄露内部路径。完成、放弃、回收/恢复都是独立命令，不允许与普通字段混在一个 PATCH 里部分成功。

当前支持的路由（前缀 `/api/v1`）：

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/tasks` | 快照 `{tasks, lists, folders, sections, filters, inboxId, dropVersion}`；任务含 `id,title,body,completed,abandoned,revision(string),listId,sectionId,sortOrder,pinnedOrder,pinnedAtUtcMs,desktopOpen,starred,kind,status,deleted,parentId,priority,allDayDate,allDayEndDate,effectiveDate,startAtUtcMs,dueAtUtcMs,createdAtUtcMs,updatedAtUtcMs,completedAtUtcMs,tags,recurrence,recurrenceCycle,continuousReminder,reminders[{id,triggerAtUtcMs,delivered}],attachments[{id,originalName,mime,size,isImage,localState,createdAtUtcMs,sortOrder}],checklist[{id,text,done}]`；清单含 `folderId,icon,color,sortOrder,archived,pinned`；附件不暴露受管路径或 SHA-256 |
| POST | `/tasks` | `{title, listId?, allDayDate?, allDayEndDate?, sectionId?, startAtUtcMs?, dueAtUtcMs?, recurrence?, reminderAtUtcMs?, reminders?}` 原子创建完整日程；`reminders` 是毫秒整数数组，与单条 `reminderAtUtcMs` 互斥，任一元素非法整单零写入；或 `{title, parentId}`（子任务继承父清单，不与日程字段混传）；清单 `kind == note` 时调 `store.createNote` |
| PATCH | `/tasks/{id}` | 普通字段 `{revision, title?, body?, starred?, priority?, tags?, listId?, sectionId?, allDayDate?, allDayEndDate?, startAtUtcMs?, dueAtUtcMs?, recurrence?, continuousReminder?, reminders?, clearPrimaryReminder?}`；完整 `reminders[{id?,triggerAtUtcMs}]` 与日期/重复/持续提醒共用一次 CAS 和事务，`clearPrimaryReminder` 不能与完整数组混用；移动清单清空旧分区；或单独 `{revision, completed}` / `{revision, deleted}` / `{revision, abandoned}` |
| DELETE | `/tasks/{id}` | `{revision}`；仅回收站任务可永久删除，子任务级联删除，返回完整快照 |
| POST | `/statistics` | `{title, body, checklist: string[]}` 对当前未保存草稿做只读统计；共享旧详情弹层的 Markdown 去标记、Qt 单词边界和 Unicode 码点算法，返回 `{words, characters}`，不保存任务 |
| POST | `/postpone` | `{ids: string[]}`；只顺延指定逾期任务，任何无效编号使整批失败，返回完整快照 |
| POST | `/tasks/{id}/drop` | Web 拖放提交 `{targetId,placement,mode,listId?,sectionId?,version}`，后端按完整兄弟集合和快照 `dropVersion` 校验并原子更新；过期落点返回 409。旧 `orderedIds` 合约仅保留兼容，同批必须属于同一真实兄弟域 |
| GET / PUT | `/view-preferences` | 读取本机视图偏好，或用 `{scope,view,mode?,order?,group?}` 更新当前清单及视图。时间线已删除：`view` 与 `mode` 只接受 `list`／`board`（其余 400），GET 只整理响应副本（旧 `timeline`／未知 mode 读作 `list`，只返回 list／board 的选项集），零写入；只改 `order`／`group` 时基于原始存储合并，不覆盖原始 mode。独立于任务库，不保存原生便签草稿 |
| PUT | `/tasks/{id}/desktop-note` | `{open: bool}`，通过 `KylinListApp` 注入的 `m_desktopHandler` 调 `TaskStore::saveDesktopState` 开关本机原生便签；只有进行中未归档任务可贴桌面 |
| POST | `/tasks/{id}/reminders` | `{triggerAtUtcMs}`（epoch 毫秒 number）新增一条提醒，返回更新后的 `{task}` |
| DELETE | `/tasks/{id}/reminders/{reminderId}` | 校验提醒属于该任务后按提醒 UUID 删除，不动同任务其他提醒 |
| POST | `/tasks/{id}/checklist` | `{revision, text}` 新增检查项 |
| PATCH | `/tasks/{id}/checklist/{itemId}` | `{revision, done}` 勾选/取消，或 `{revision, text}` 改名且保持检查项 UUID |
| DELETE | `/tasks/{id}/checklist/{itemId}` | body `{revision}`（JSON）删除指定检查项 |
| POST | `/tasks/{id}/attachments` | 任务附件二进制上传路由，请求头携带 Base64 文件名和十进制字符串 revision；单文件 1 字节至 2 MiB，复用 TaskStore 原子导入，成功 `201 {task}`，多文件由前端按最新 revision 逐个提交 |
| POST | `/tasks/{id}/attachments/{attachmentId}/open` | `{revision}`；校验附件归属后由 Qt 调用系统默认打开器，返回 `{ok:true}`；不接受网页传入路径，不推进任务 revision |
| POST / PATCH / DELETE | `/lists[/{id}]` | 新建、编辑外观/归档/置顶；删除清单须带 `{revision}`，收集箱不可删，清单内任务/笔记进入回收站，删除返回完整快照 |
| POST | `/lists/{id}/duplicate` | `{revision,mode}` 原子复制整清单；`active / all-preserve / all-reset` 分别只复制未完成、全部保留完成、全部重置完成，返回 `201 {list,snapshot}`，附件生成独立记录和受管文件副本 |
| POST / PATCH / DELETE | `/folders[/{id}]` | 新建/改名及 emoji/删除文件夹；写操作带字符串 `revision`，删除返回完整快照，清单移至顶层且任务保留 |
| POST / PATCH / DELETE | `/sections[/{id}]` | 新建/改名/删除分区；删除返回完整快照，任务移至未分区且内容保留 |
| POST / PATCH / DELETE | `/filters[/{id}]` | 保存过滤器 CRUD；复用 `ViewDef/view_defs`，名称 1..64，spec 经原生 FilterSpec 白名单规范化，PATCH/DELETE 使用字符串 revision CAS，删除返回完整快照并写 tombstone/outbox |
| GET / PUT | `/settings` | 读取设置 / 修改 `{autostart?, showCompleted?, showDetails?, sidebarHidden?, calendarWeeks?}`；显示偏好复用 QSettings 并跨重启持久化，`calendarWeeks` 只接受整数 4/5/6；隔离运行不读真实自启且拒绝 autostart 写入，但允许写临时设置目录中的显示偏好 |
| GET / PUT | `/workspace-widths` | 读取或修改 `{sidebar?, detail?}`；`0` 为默认，实值分别为 180–420 和 326–640 的整数像素，本机 QSettings 持久化 |
| GET | `/profile/brand` | 返回当前显示名和可选的规范化 PNG Logo，不暴露本机文件路径 |
| GET / PUT / DELETE | `/profile/avatar` | 本机会话鉴权；GET 为 `image/png` 或默认头像 `204`，PUT 接收不超过 4 MiB 的 PNG/JPEG（支持解码插件时也可用 WebP），重新裁切编码并原子写入。删除恢复产品 Logo，不改任务库或备份 |
| POST | `/update/handshake/{poll,ack,leave,cancel}` | 本地浏览器页面用独立标识上报草稿与保存结果；确认安装后原生端等保存完成、再冻结写入并交给安装助手，见[更新说明](updates.md) |

**两个容易误解的数据语义（重要）**：
- 接口和前端字段 `starred` 实际映射的是 `TaskStore` 的 `pinnedAt`（置顶），UI 文案已经统一改为“置顶 / 取消置顶 / 已置顶”，图标用 `pin-task` / `pin-task-section`（`pin-task-section` 是图钉样式）。如果要恢复滴答的“星标/重要”独立语义，需要改模型映射，不要混着叫。
- `EntityKind::Note`（笔记，存在于笔记清单里）与 `DesktopNote`（桌面便签投影，`desktopOpen`）是两回事。笔记可以贴到桌面成为便签；关掉便签只关闭投影（`desktopOpen=false`），不删除任务或笔记。

### 4.3 `KylinListApp` 装配与原生提醒

- `src/main.cpp`：`--background` 或 `--smoke-test` 时 `startHidden=true`，不会自动弹浏览器；普通启动且无 `--background` 时打开浏览器。`setQuitOnLastWindowClosed(false)` 保持常驻。
- `KylinListApp::init`：打开 `Database` → 建 `TaskStore` → 建 `NoteManager` → `startWeb()`（失败则 init 失败并弹错）→ `TrayController` → 连接托盘/便签/单实例信号 → `m_notes->restoreAll()` → `InstanceChannel` → `ReminderScheduler` → `setupUpdates()` / `setupStats()` → 非隐藏则 `openTask()`。
- 静态资源查找（`startWeb`）：先找 `<exe目录>/web/index.html`（Windows 和构建树 `bin/web`），Linux 下找不到则按前缀回退到 `../share/kylinlist/web` 或（bundle 布局 `lib/kylinlist/kylinlist`）`../../share/kylinlist/web`。
- 浏览器启动 `openTask(id, quickAdd)`：URL 为 `m_web->launchUrl(id)`（fragment `#token=...&task=...`），需要快速添加时追加 `&quick=1`。Linux 用 `QProcess::startDetached("xdg-open", ...)` 并**显式移除 `LD_LIBRARY_PATH`、`QT_PLUGIN_PATH`、`QT_QPA_PLATFORM_PLUGIN_PATH`、`QT_QPA_PLATFORM`**，防止自带 Qt bundle 的库和插件污染系统浏览器；Windows 用 `QDesktopServices::openUrl`。
- 原生提醒弹窗 `showReminder(entityId, reminderId)`：按提醒 UUID 建 key 防重复窗口（`m_popups`），`ReminderPopup` 是顶层 `Qt::Tool | Frameless | WindowStaysOnTop | NoDropShadow` 窗口，按钮支持打开详情（`openTask(id)`）、完成（先 `m_notes->flushAll()` 再 `setCompleted`）、关闭（不改任务状态）、延迟 15/30/60/180 分钟（`snoozeReminder(reminderId, minutes)` 只移动对应那条提醒）。`taskChanged`、`groupsChanged`、`tasksReset` 都会重验并关闭已失效弹窗（如任务被完成、删除、归档）。
- 托盘菜单（`TrayController`）有“打开待办面板”（发 `panelRequested` → `openTask()` 打开 WebUI）、“新建任务”（带 `quick=1` 打开网页并聚焦快添）、“新建桌面便签”（`m_notes->createNote()` 原生便签）、“显示/隐藏桌面便签”，以及“桌面小组件”“使用统计…”“导出备份…”“覆盖恢复…”“检查更新…”“退出”。单击/双击托盘图标同样打开 WebUI。统计、更新、备份恢复当前复用原生 `StatsDialog`、`UpdateDialog` 和 Qt 文件对话框，是一次过渡接线：最终这些功能在 WebUI 里也要有入口（见 §7.3）。
- 网页任务行和看板卡片右键可「贴到桌面」或「从桌面移除便签」，与详情入口共用单任务 `desktopOpen`；不打开网页详情，也不改变置顶状态。
- 托盘「桌面小组件」打开单个原生窗口：标题下拉切换智能视图或未归档清单，快添和完成状态与 WebUI 共用 `TaskStore`。窗口范围、位置、尺寸、已完成显示偏好及打开状态只保存在本机设置；正常退出保留打开状态，关闭小窗后下次不会自动打开。

### 4.4 Web 前端结构与行为（`web/src/`）

- 入口 `main.ts`：`readLaunch(window)` 解析 fragment（`launch.ts`），清掉地址栏 hash，token 存 `sessionStorage['kylinlist.session']`，同标签页刷新可恢复会话；新 token 进来时会清掉旧会话遗留的未提交草稿缓存 `kylinlist.pending`。
- 状态 `tasks.ts`（Pinia setup store）：
  - `shallowRef` 存快照，5 秒定时轮询（页面隐藏时暂停）+ 窗口 focus / visibilitychange 时刷新。
  - 代次号 `generation` 防止迟到的 GET 覆盖刚完成的写入；写入期间暂停轮询。
  - 详情草稿 `draft` 只跟踪 `title` 和 `body`（800ms 防抖自动保存 + `Ctrl+S` 立即保存）；输入法组词 `compositionstart/end`（含 `keyCode === 229` 判断）期间不触发保存；保存过程中继续输入的字符会保留在新 revision 上继续保存。
  - 409 冲突不丢草稿，界面显示冲突提示、可查看服务端最新版本并选择放弃重载。
  - 切换任务/视图前 `flush()` 草稿，失败则阻止切换并提示；`beforeunload` 在有脏数据时拦截，`pagehide` 把未提交草稿写入 `sessionStorage` 供同标签页恢复（恢复时若 revision 已变会标冲突而不直接覆盖）。快添标题仍是组件局部输入，完全为空时切换视图不创建实体、不发请求也不阻塞；已有任务被清空标题则继续严格校验，绝不能套用“空草稿直接丢弃”而误删或静默放走已有数据。
- 视图与组件：
  - `App.vue`：左侧 50px 工具栏（任务、搜索、日历、底部设置；没有独立“笔记”rail）、240px `Sidebar`、中间 `TaskPane` 或 `MonthView`、右侧 `DetailPane`，以及清单/文件夹/分区/设置对话框、搜索浮层、全局撤销 Toast 和唯一 Tooltip。搜索按钮先打开模态 `SearchPalette`，再由“完整搜索”携带关键词进入筛选页；`Ctrl+K`/`Ctrl+F` 同样打开浮层。月历无选中任务时全宽，有选中任务时详情为可关闭覆盖层。快捷键：`Ctrl+S` 保存、`Alt+N` 聚焦快添、`Esc` 分层关闭；浏览器保留的 `Ctrl+N` 不拦截。文件拖放只拦截 `DataTransfer.types` 含 `Files` 的事件，不影响任务排序/月历拖放；目标是当前已选任务，上传前先 flush，未选择任务、回收站、归档清单或模态对话框状态下不会误传。
  - `Sidebar.vue`：智能视图（所有、今天、明天、最近 7 天、已置顶、已贴桌面）、收集箱、顶层清单与文件夹混合排序/折叠、清单归属和外观（含已归档折叠、新建清单/文件夹）、底部历史视图（已完成、已放弃、回收站）。清单右键支持编辑、置顶/取消置顶、整清单复制、归档/取消归档和删除；置顶只在当前容器内优先排序，复制弹窗提供“只复制未完成 / 全部保留完成 / 全部不保留完成”三种范围。主导航 20px 图标使用完整正文墨色、图标到文字 6px，弱色只留给计数和次级操作；底部 78px 迷你周历可展开为 42 格月历。清单与文件夹图标统一由 `EmojiGlyph` 显示。
  - `CalendarSidebar.vue`：完整月历打开时替代普通任务导航，提供小日历、清单多选、标签多选、全部/所有笔记/已过期内置过滤器及自定义过滤器列表与数量。日历选择独立于普通 `scope` 和搜索条件；清单/标签内部按任一匹配，维度之间取交集。普通过滤器与高级 AND/OR 条件树通过 `FilterDialog.vue`、`FilterGroupEditor.vue` 编辑，保存后同时可在 `SearchPalette` 应用；有日期的笔记可以进入月历，无日期笔记只参与数量和预览。
  - `TaskPane.vue`：64px 标题栏、39px 快添栏（带日期与可选分区，回车始终创建任务，不提供任务/笔记切换）、分组任务行和右侧详情。任务行左侧 3px 全高色条来自所属清单 `TaskList.color`，与优先级旗帜是不同语义；排序作用于树根，后代按持久化的同父顺序展示；拖放使用服务端校验的落点命令。看板复用范围、选中任务和详情，但独占工作区：不渲染右侧停靠详情列，点击卡片才以浮卡打开同一个 `DetailPane`（见 §6.19）；看板下的排序／分组与清单选项菜单改为视口浮层。笔记仍可与任务混在同一清单，通过既有实体/搜索类型能力处理。
  - `DetailPane.vue`：48px 顶栏（关闭按钮窄屏显示、复选框、日期与提醒 chip、提醒铃、信息弹层含创建/修改/完成时间和字数）、父任务链接、标题 input（Enter 聚焦正文）、`MarkdownEditor.vue` 结构化正文（ProseMirror 即时标题/行内格式/列表/文档内检查项，history/keymap/composition，选中浮工具与安全链接）、附件区（按类型使用项目原始图标，原始文件名、大小、缺失/损坏状态、多文件选择入口，点击交给系统默认程序打开）、检查项列表与连续回车添加、内联 `TagEditor` 标签芯片和建议、提醒列表（单条删除）、子任务列表与添加、底栏（所属清单、文本格式、更多操作：优先级 4 色旗帜、子任务、检查项、放弃/恢复、标签编辑对话框、置顶、贴到桌面、移到回收站/恢复）。`SubtaskDetailDialog.vue` 复用完整详情和同一草稿模型，弹窗内导航使用 ID 栈，保存成功才关闭并恢复父任务。附件响应推进 revision 时只移动草稿基线，保留正在输入的正文、检查项、子任务和标签草稿。
  - `ScheduleDialog.vue` + `DateGrid.vue`：快添与详情共用的 260px 日期/提醒弹层（时间段 300px），主日期卡片保持挂载，时间、提醒和重复在原位层进入/返回，不显示“北京时间”但继续使用 `Asia/Shanghai` 与 UTC 毫秒。时间段开始/结束日期在对应行下展开共享 `DateGrid`，时间为受控 `HH:mm` 与 48 个半小时选项。提醒使用可多选的相对提前量、自定义数字+分钟/小时/天/周和真实时刻预览；子页取消恢复、确定保留到主草稿，主确定才把日期、完整提醒数组和任务级持续提醒开关一次 PATCH。重复覆盖年/工作日/法定节假日/艾宾浩斯及每 N 天周月年、星期多选和跳过法定节假日。月份导航统一 8×8、1px 灰色空心圆回今天和 12px 同灰色箭头，任务数量点仍为蓝色。
  - `MonthView.vue` + `calendar.ts`：连续月份、周一至周日网格、ISO-8601 周序号、离线农历/固定节日（1900-01-31 至 2101-01-28，明确不含二十四节气）、4/5/6 周显示密度（QSettings 持久化）、日格创建/完成/当天弹窗和键盘导航。定时跨日任务按 Asia/Shanghai 闭区间展开；从任意日段拖动时按抓取日整体平移，只 PATCH `allDayDate/startAtUtcMs/dueAtUtcMs`，保留时刻、时长、正文、提醒和重复规则。
  - `EmojiField.vue` + `EmojiGlyph.vue`：清单/文件夹使用分类、中文别名搜索、键盘网格、随机和恢复默认的预置选择器，不再是 Emoji 文本输入。固定 Twemoji 14.0.2 的 306 个彩色 SVG symbol 随 JS 离线打包，许可与校验见 `THIRD_PARTY.md`；库外历史字符串仍保留，但界面显示项目默认 SVG，不退化为系统字体。
  - `tooltip.ts` + `Tooltip.vue`：全局唯一黑底白字提示，鼠标静止 500ms 后显示，支持视口翻转/夹取、键盘焦点、触摸忽略和 `aria-describedby` 精确恢复；锚点位于模态 dialog 时把提示层移入该 top-layer。业务组件不再依赖原生 `title`。
- 时间处理统一走 `views.ts` 里的 `Intl.DateTimeFormat('zh-CN', { timeZone: 'Asia/Shanghai', ... })`，与 Qt 端默认 `Asia/Shanghai` 一致，不依赖浏览器所在时区（有对应测试覆盖 UTC 跨日边界）。

### 4.5 图标管线（复用原库，别再手画）

- 数据源：`src/ui/icons/IconData.gen.cpp`（949 条 `IconEntry{id, viewBox, rootAttrs, body, mono}`，由 `tools/generate_icons.py` 从历史素材生成，不要手工编辑这个生成文件）。
- 构建插件 `web/icon-sprite.mjs`：Vite 构建和 dev 时读取该 `.cpp`（`fs.readFileSync` + 正则解析每条 `IconEntry`），只提取 `web/src/icons.ts` 里声明的图标（含 `today-icon-1..31`、星期变体、`priority-1..3` 和附件类型图标等），拼成一个隐藏的 `<svg><symbol id="kl-...">…</symbol></svg>` sprite 注入 `index.html` 的 `<body>` 开头。
  - `mono == true` 的条目根节点写 `fill="currentColor"`；多色条目（如 `priority-1..3`）保留原始根属性和内部 `fill="#4772FB"` 等颜色，保留原始 `viewBox`（例如侧栏工具图标是 `0 0 28 28`，`md-tl-text` 是 `0 0 16 16`，不强行塞进 24×24）。
  - 把 `more` 图标里内嵌的 `<style>#more .st0…</style>` 替换为 `fill-rule="evenodd" clip-rule="evenodd"` 属性；对原始 glyph 中固定的 `style="mix-blend-mode:passthrough"` 只剥离该声明、保留图形。所有选中图标都断言不含 `<script>/<style>/<foreignObject>`、其他内联 `style=` 或 `href=`，保证严格 CSP 下零告警。
  - 内联在 HTML 里使 `index.html` 约 303 KB（gzip 约 79 KB），本地回环加载无压力，且符合 `assetsInlineLimit: 0` 与 CSP `img-src 'self' blob:`（没有用 `data:` URL）。
- `web/src/icons.ts` 维护“语义名 → 原始图标 ID”映射，`Icon.vue` 只渲染 `<svg><use href="#kl-..."/></svg>`。支持 props：`name, size(默认20), filled, day(1-31 用 today-icon-N), weekday(0-6 用 today-icon-su..sa), priority(1-3 用 priority-N)`。`TaskCheck.vue` 用 `checkbox`（常态）/ `hover-checkbox`（悬停）/ `completed`（已完成）/ `abandoned`（已放弃）原图标切换，CSS 控制显隐。
- 需要新图标时：先在 `IconData.gen.cpp` 里 `grep` 找现成 id（参考 `AppIcons.cpp` 的 `iconNameFor` 映射表），加进 `icons.ts` 的 `icons` 和需要额外引入的 `iconIds` 集合，`npm test` 里 `icons.test.mjs` 会自动验证能否提取、CSP 是否安全。

### 4.5.1 Chromium 78 兼容门禁

- Vite 保持 `build.target/cssTarget = 'chrome78'`、单份原生 ESM 和零内联资源。生产入口先执行固定 `core-js@3.52.0` 的按需补丁，再载入业务模块；target 只负责语法，不等于运行时 API 验证。
- `npm run build` 串行执行 `check:css`、vue-tsc、Vite 和 `check:dist`。CSS 扫描阻断 flex `gap`、裸 `inset`、`aspect-ratio`、`:is()/:has()/:focus-visible`、`overflow-wrap:anywhere` 等旧引擎缺口；dist 检查唯一外部 module script、无内联脚本/事件/legacy loader，以及资源路径与 `LocalWebServer` 白名单一致。
- `npm run test:chrome78` 使用真实 `C:\Chrome78\chrome.exe`（或 `CHROME78` 绝对路径）、全新临时 profile、原生 CDP 和回环内存合成 JSON/二进制 API，CSP 与 Qt 服务端完全一致。缺浏览器、版本不符、脚本异常、CSP 违规、资源失败或关键链路失败都必须非零退出；不能用现代 Playwright 可执行文件替换来冒充 Chrome 78。
- Linux/Windows CI 每次运行静态检查和生产构建；真实 Chrome 78 步骤只在 runner 明确配置 `vars.CHROME78` 时执行。默认 GitHub runner 没有该浏览器，因此静态 CI 通过不能写成“远端真实 Chrome 78 已通过”。

### 4.6 安装身份、自启与用户级离线安装器

- **安装身份 `user-bundle`**（`src/app/updates/InstallIdentity.cpp`）：
  - Linux 可执行文件 canonical 路径在 `/usr` 或 `/usr/local` 下：按布局校验 `system-qt`（`bin/kylinlist`）或 `bundled-qt`（`lib/kylinlist/kylinlist`），保持原有规则。
  - 其他路径下 `.../lib/kylinlist/kylinlist`：必须读**同一 prefix** 下 `share/kylinlist/install-info.json`，且 `variant` 必须严格等于 `user-bundle`，拒绝符号链接逃逸，无环境变量覆盖回退。
  - `UpdateService` 通过 v1 清单独立可选的 `userBundles` 匹配用户包；该字段缺失也不会使用 deb 代替。旧客户端需要手动升级一次。`KylinListApp` 核对待安装记录的 platform/arch/installVariant，避免用户版误确认其他安装形式的遗留记录。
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
- **完整应用的 Chromium 78 / 86 实跑仍未做**。本轮仅 `ColorField` 的独立生产包 harness 在真实 `C:\Chrome78\chrome.exe`（78.0.3904.108）完成 65 项检查；这不能外推为完整应用、Chromium 86 或麒麟系统浏览器已验收。完整应用的综合验收仍使用本机新版 Chrome，代码继续按 `chrome78` target 构建。
- 旧麒麟真机的安装器双击、浏览器兼容性、中文输入法（fcitx/ibus 与网页 input）、托盘、X11 窗口层级、飞腾 ARM64 表现。

### 6.5 本次接续新增结果（当前工作区）

- WebUI 新增设置入口与登录自启开关（隔离运行不读/不写真实自启）、完成/放弃/回收站撤销 Toast、同清单默认拖放排序、文件夹与清单外观、分区新建/改名/删除及任务分区分配。默认排序按旧模型先比较 `sortOrder`，再以创建时间倒序和 ID 打破并列。
- Windows 标准 `build-webui` 已重新全量编译；offscreen CTest 10/10、原生提醒测试、`test_webdesktop`、`test_webtaskapi` 17/17 均通过。Web Node 测试增至 20/20，严格类型检查和 Chrome 78 目标生产构建通过。
- 隔离 Chrome + 真实 Qt 后端已验收设置隔离状态、文件夹和清单外观、分区、撤销、HTML5 拖放及刷新后的持久顺序；无页面脚本/控制台错误或空图标。此结果仍是本机新版 Chrome，不是 Chromium 78/86 或麒麟真机。
- 安装器跨版本运行进程检测已改为检查 `versions/` 下全部受管程序（含 ` (deleted)` 后缀），新增旧版本运行时拒绝升级的合成回归；WSL Ubuntu-24.04 合成测试再次通过。Windows 部署和安装测试脚本新增 Web 首页与 JS/CSS 存在性断言，本地全新目录部署冒烟通过。
- Ubuntu 16.04/20.04 真实构建、Linux Autostart、真实 user-bundle 的 X11 安装/升级/卸载及 CI 仍未运行；本机没有可复用构建镜像，未获授权前没有拉取镜像或安装 apt 包。

### 6.6 `39f7312` 之后的当前工作区（尚未提交或推送）

- **浏览器可达性与 Linux 构建修正**：`LocalWebServer` 会避开 Chromium 受限端口并重新监听，而不是要求用户关闭浏览器安全限制；Web 资源清理改用 CMake 3.16 已支持的 `cmake -E remove_directory`。`test_localweb` 覆盖端口白名单，Linux 双架构远端结果仍待下一次 push 后确认。
- **日程与设置闭环**：快添可在一次 POST 中保存起止时间、提醒和重复；清除日期只删除最早主提醒；逾期任务可确认顺延。`showCompleted`、`showDetails`、`sidebarHidden` 通过 QSettings 跨重启恢复，不再依赖随动态端口失效的 localStorage。
- **详情与键盘细节**：优先级移到详情顶栏；日期月历随已有任务换月，时间/重复子页支持定位、Enter 和非法规则留页；检查项支持双击/F2 改名、Delete 删除；搜索覆盖检查项；Space 完成、Enter 打开、方向键跨行内按钮导航；Esc 先关闭弹层或取消当前输入，不误关详情。未提交的检查项、子任务和标签弹窗输入均纳入刷新恢复；标签弹窗恢复时会重新展开。信息弹层与旧 Qt 共享 `TextStatistics` 核心，实时统计标题、Markdown 正文纯文本和检查项，字数使用 Qt 单词边界、字符数使用 Unicode 码点，支持未保存草稿且不保存任务。
- **移动、删除和右键**：详情可按清单名或文件夹名搜索移动目标，同名清单显示所属文件夹，移动清空旧分区；回收站支持永久删除确认及子任务级联；清单删除把任务/笔记送入回收站。任务行和侧栏清单/文件夹右键支持对应命令，包含视口边界、方向键/Home/End、Esc、外部点击和焦点恢复。首次打开时等待 Vue 更新命令列表，已修复空菜单时序问题。
- **已通过的自动化**：`npm --prefix web run build`（含 vue-tsc）与 Chrome 78 目标产物构建通过；Node 测试 **24/24**；Windows offscreen 全量 CTest **10/10**，其中 `webtaskapi` 覆盖移动清分区、永久删除、清单删除、完整日程和共享统计；旧 Qt 信息弹层原有用例继续通过；原生 `QT_QPA_PLATFORM=windows` 下 `test_webdesktop` 与独立提醒窗口用例通过。
- **已通过的真实浏览器综合验收**：使用本机新版 Chrome、真实 Qt 后端、临时数据库和隔离 QSettings，覆盖上述组织/设置/弹层/检查项/日程/快捷键，以及首次右键、移动清单刷新持久化、清单/文件夹右键编辑删除、永久删除与子任务级联；另实测信息弹层样例字数 7/字符数 35，修改草稿后为 5/26，标签弹窗刷新后保留文字并重新展开。页面无脚本或控制台错误、无空图标。脚本只保存在忽略的 `.tools/`，启动 token 不写终端或异常。
- **仍未验证/未交付**：Ubuntu 16.04/20.04 容器和新一轮 GitHub CI、真实 user-bundle/X11、Chromium 78/86、旧麒麟与飞腾 ARM64 真机。标签视图、Markdown 正文渲染、附件、活动日志等旧功能缺口不因本轮核心交互完成而消失。本轮改动未提交、未推送，不能描述为已发布或已远端验收。

### 6.7 搜索、日历、混合清单与颜色对齐（当前工作区）

- **排版按角色调整而非全局加粗**：正文保持 14px/400、主标题 20px/400，字体栈改为 system-ui 优先并保留离线中文回退；侧栏分区标题 12px/700。正文、辅助信息、计数、placeholder 和星期分别使用既有语义墨色，避免整页统一浅化。继续复用原始图标几何和 SVG sprite，没有新增手画替代图标。
- **同一清单混合容纳任务和笔记**：`POST /tasks` 接受实体级 `kind: task|note`（缺省 task），日程/提醒校验按实体类型执行；新建清单不再接受或暴露容器类型。数据库 schema 和 `Entity.kind` 未改，移动清单只改变 `listId` 并清旧分区，不隐式转换实体。快速添加始终创建任务，不提供类型切换；笔记仍通过既有实体能力和搜索类型筛选保留，混合清单不回退。
- **两种搜索入口已拆开**：rail“搜索”和 Ctrl/Cmd+K/F 先打开居中关键词浮层，支持即时结果、方向键/Home/End、Enter、Esc、外部点击和焦点恢复；“完整搜索”再携带关键词进入筛选页，支持清单、标签、日期、优先级、类型、状态组合并显示结果数与命中字段。空查询且没有筛选条件不会误列全部实体。
- **两套日历联动**：侧栏小日历收起为一周 78px，展开为六周 238px，支持任务点、今天/选中态和键盘导航。独立日历使用 rail 后的完整工作区宽度，月历打开时隐藏侧栏和详情列、退出后恢复；支持连续月份加载、上一月/今天/下一月、当天查看/添加、打开详情、拖改日期，以及关闭重开保留月份。全天拖改只改 `allDayDate`，定时任务按日期差平移 UTC 毫秒并保留上海时区时刻。截图复核曾发现空详情列仍占约 35vw，已修复并增加左右边缘断言。
- **颜色选择不再是 HEX 下拉框**：清单表单直接提供无颜色、7 个快捷色和彩虹自定义入口，18px 色块与双环选中态。二级弹层移植旧 Qt 的 5 组 40 色、HSV 饱和度/明度平面、色相条和高级 HEX 输入；支持键盘、焦点恢复、小视口重定位。非快捷色回填自定义入口；选色只改清单草稿，取消/Esc 不提交，父表单的“新建/保存”才写后端。动态色值通过 Vue CSSOM 绑定，未放宽严格 CSP。
- **当前自动化结果**：`npm --prefix web run build`（含 vue-tsc，chrome78 target）通过；Node 测试 **32/32**，其中 5 项颜色测试覆盖 HEX/HSV、7 色/40 色快照及与旧 Qt 源码交叉比对。Windows `build-webui-deploy-check` 编译通过，按 §8.2 补齐 Qt DLL/插件环境后 offscreen CTest **10/10**；原生 `QT_QPA_PLATFORM=windows` 下 `test_webdesktop` **3/3**、`test_webtaskapi` **22/22**。裸跑 CTest 曾因缺 Qt DLL 返回 `0xc0000135`，不是业务断言失败。
- **真实联动结果**：本机新版 Chrome + 真实 Qt + 临时数据库/隔离 QSettings 综合脚本通过，覆盖上述搜索、混合清单、日历、颜色及 §6.6 的既有组织/日程/弹层回归；验证快捷色 POST、自定义色 PATCH、父表单取消恢复、刷新后的非快捷色回填、日历拖改和全宽几何，无页面脚本/控制台错误或空图标。真实 **Chrome 78.0.3904.108** 的独立 `ColorField` 生产包 harness **65/65** 通过，无控制台/CSP 错误；真实应用截图确认返回箭头图标正常，但完整应用仍未在 Chrome 78 跑过。
- **证据与边界**：集成截图和综合脚本只在忽略的 `.tools/`；Chrome 78 独立 harness 与截图在仓库外系统临时目录。没有使用真实用户数据、真实自启或打印启动 token。Linux 双容器、完整应用 Chromium 78/86、真实 user-bundle/X11、旧麒麟和飞腾 ARM64 仍未验证；本轮未提交、未推送、未触发新 CI。

### 6.8 Chrome 78 门禁、彩色 Emoji、Tooltip 与完整月历（上一阶段）

- **导航与组件对齐**：主导航图标使用完整正文墨色和 6px 图标文字间距；rail 只保留任务、搜索、日历，搜索先开浮层；快添始终创建任务；任务行左侧增加所属清单的 3px 全高色条。全局 Tooltip 替代原生 `title`，清单/文件夹换成 306 项离线 Twemoji 彩色 SVG 选择器。
- **月历与日期修正**：接入 ISO 周序号、离线农历/固定节日、4/5/6 周 QSettings 偏好、跨日任务展开和按抓取日整体拖动。真实联动额外发现并修复了原生日期 dialog 被上下定位拉满、sticky 星期表头遮挡周数菜单、连续月历标题提前切到下个月三个实际绘制/交互问题。
- **静态与单元验证**：`npm --prefix web test` 最终 **89/89**；其中 12 项日历测试另在 `America/New_York` 和 `Pacific/Kiritimati` 时区分别通过。`npm --prefix web run build` 通过 CSS 兼容检查、vue-tsc、Vite 和 dist 合约检查。Windows `build-webui-deploy-check` 重新编译后，原生 `QT_QPA_PLATFORM=windows` 全量 CTest **10/10**。
- **真实 Chrome 78 生产包门禁**：在最新 dist 上执行 `node web/scripts/test-chrome78.mjs`，真实 `C:\Chrome78\chrome.exe`（78.0.3904.108）**112/112** 通过。覆盖 306 个 Emoji 非空彩色渲染、原生 CDP 指针/500ms Tooltip、清单与文件夹保存、3px 色条、快添默认任务、搜索浮层到完整筛选、月标题/周序号/农历/周数菜单，以及跨日源段拖动后的字段保持；严格 CSP、页面异常、Promise rejection、console error/warn、HTTP ≥400 和请求失败均为 0。此门禁使用回环内存合成 API，不冒充真实 Qt 联动；后者由下一条单独验证。
- **真实 Qt + 本机新版 Chrome**：临时数据库/隔离 QSettings 综合脚本通过，覆盖彩色 Emoji 持久化及非空渲染、500ms Tooltip 与 dialog top-layer、日期弹层自然高度、任务色条、搜索/组织/详情既有链路，以及周序号、农历、4/5 周设置、月标题归属和跨日中间段真实拖放；拖后上海时刻、时长、正文、提醒、重复规则保持。脚本和截图留在忽略的 `.tools/`，没有真实用户数据或 token 外泄。
- **第三方与安装暂存**：`THIRD_PARTY.md` 记录 Twemoji 版本、commit、归档 SHA-256 和 CC-BY-4.0；CMake 将 `LICENSE-GRAPHICS` 与 `NOTICE.txt` 装入 Windows/Linux 文档目录。Windows 临时前缀 `cmake --install` 已验证 `web/index.html`、第三方说明、署名和许可证均存在。
- **体积提示**：当前单份 JS 约 702KB，Vite 保留 >500KB 警告；没有通过提高阈值隐藏。后续可评估彩色 sprite 的加载拆分，但不能为拆包引入旧浏览器不兼容的双产物或运行时 CDN。
- **仍不由此覆盖**：Chromium 86、Linux 双容器与新一轮 CI、真实 user-bundle/X11、旧麒麟和飞腾 ARM64 仍需各自实测；其他旧功能缺口见 §7。本轮未提交、未推送、未触发 CI。

### 6.9 时间段、完整右键菜单与共享迷你日历（当前工作区）

- **创建与编辑共用完整日期工作流**：快添和已有任务均有“日期 / 时间段”，支持开始、结束、具体时刻和全天范围。快添确定只形成草稿，标题 Enter 才创建；已有任务按 revision 做最小 PATCH，反向区间在提交前拒绝。摘要、清除、重复、提醒及重开读取使用同一模型。
- **schema v8**：`entities` 新增可空 `all_day_end_date`，v7→v8 单事务迁移，v5/v6 逐级升级；实体 JSON/备份使用可选 `allDayEndDate`，缺键即单日全天。重复实例、顺延、拖放和原生旧单日入口都保持范围天数，切到具体时刻或清除时同步清空结束日。
- **右键命令全部接通**：日期与优先级快捷区、添加子任务、关联主任务、置顶、放弃、移动到、标签、副本、`kl:<UUID>` 链接、任务/笔记转换和删除均有真实实现及键盘路径。`POST /tasks/{id}/duplicate` 沿用核心副本语义：保留正文、标签、优先级、范围和检查项（新 ID），不复制提醒/重复、父级或子任务；`convert` 只在 Web 隐藏笔记的日程/提醒/重复，SQLite 原样保留，转回恢复。关联主任务复用 `/drop`，提交含父任务和源子树的完整目标顺序，不重置父任务既有排序。
- **共享月份与迷你日历**：`MonthNavigator` 同时服务日期弹层和迷你日历，内嵌 12 月面板支持翻年、方向键/Home/End/Esc 与焦点恢复。迷你日历保持收起 7 格 78px、展开 42 格 238px，跨日任务在开始/中间/结束日记点，选中点保持对比；2026/2027 法定节假日与调休来自离线表，越界不伪造。
- **真实联动修正**：本轮实测而非仅靠类型检查发现并修复了详情添加子任务后误报冲突、共享标签对话框刷新后不重开、设父请求缺父任务导致 409、父任务排序被重置，以及 Chrome 78 十二小时制原生控件裁切日期/小时的问题。时间段模式最终为 300px，普通日期弹层仍为 260px；时间段、右键菜单、月份面板和跨日任务点均有局部截图。
- **真实 Chrome 78 生产包门禁**：真实 `C:\Chrome78\chrome.exe`（78.0.3904.108）最终 **321/321** 通过。新增快添/已有任务时间段与全天范围、创建前零 POST、最小编辑和反向区间拒绝；逐项执行右键日期/优先级、子任务、设父、置顶、放弃、移动、标签、副本、链接、转换和删除，覆盖 Shift+F10、子菜单左右键、Esc 分层关闭、视口夹取与焦点恢复；迷你日历检查 7/42 格、12 月面板、翻月/翻年、跨日/选中点和法定节假日。CSP、异常、Promise rejection、console error/warn、HTTP ≥400、网络失败均为 0。截图在忽略的 `.tools/chrome78-evidence/`，日期与时间的完整文本已分别按 Chrome 78 和本机新版 Chrome 目检。
- **已通过的自动化与联动**：Web Node **110/110**；13 项日历测试另在 `America/New_York` 与 `Pacific/Kiritimati` 各 **13/13**。CSS 兼容、vue-tsc、生产构建与 dist 合约通过。Windows 标准 CTest **10/10**。真实 Qt + 本机新版 Chrome 的既有综合脚本和新增范围/命令脚本均通过，后者覆盖时间段与全天范围落库、最小编辑、月份面板、任务点、副本、设父、转换恢复与剪贴板。
- **原生 Windows UI 边界**：新增两个范围用例在 `QT_QPA_PLATFORM=windows` 单独通过；全量原生 UI 跑仍出现 Emoji 字体注册、日期区手型两项失败，随后在 `sectionHeaderToggleCollapsesRows` 崩溃。手型与崩溃在旧 `build-webui` 二进制上同样复现，字体用例单独通过；因此不将原生全量结果写成全绿，也不归因于本轮范围改动。标准 CTest 结果单列如上。
- **仍未覆盖**：Chromium 86、Linux 双基线、真实安装包/X11、旧麒麟与飞腾 ARM64 未因上述 Windows 结果而视为验收。所有应用联动只用临时数据库、隔离 QSettings 和合成内容；未提交、未推送、未触发 CI。

### 6.10 文件夹聚合、搜索详情、日期子页与月历配色（上一阶段）

- **导航与文件夹**：月历保留可开合的侧栏，侧栏内有共享小日历和清单选择；文件夹名称打开 `folder:<id>` 聚合，独立箭头只折叠成员。聚合计数、任务/笔记混合、归档排除、删除回退和快添目标共用 `matches()`/`taskGroups()`，空文件夹不快添。所有月份导航在前后箭头间提供蓝点回今天，完整月历另有可见“今天”文字。
- **搜索与命令分离**：功能栏搜索是“任务 / 标签 / 清单 / 过滤器”页签浮层，含空状态、真实计数、命中字段、日期和结果详情；详情复用 `DetailPane` 的同一草稿与编辑命令，可返回结果。Ctrl+K 是独立可执行命令面板，Ctrl+F 打开搜索浮层，不再把指令和关键词混在一个输入框。
- **日期子页**：时间使用受控 `HH:mm` 文本和 48 个半小时选项，时间段/自定义提醒使用明确日期时间格式，不依赖 Chrome 78 地区格式；子页固定卡片并内部滚动。提醒支持多选、取消、自定义和去重，已有任务仍按 UUID 逐条立即增删，快添在标题提交前只保留草稿。重复编辑只接受 `DAILY|WEEKLY|MONTHLY` 与 `INTERVAL=1..999`，不再展示后端会拒绝的“每年/工作日”。
- **快添多提醒原子创建**：`POST /tasks` 新增 `reminders: number[]`，与 `reminderAtUtcMs` 互斥；后端先校验全部毫秒整数，再在 `TaskStore::createTask` 的同一次 `prepareSave()+commit()` 中写入，非法数组零写入。没有新增数据库字段，也没有创建后连续补提醒的部分成功路径。
- **清单与月历细节**：清单右键接通归档/取消归档，编辑弹窗有实时图标+标题预览；自定义彩虹圈保留 1px 表面色间隔并验证圆心。快添日期入口使用语义蓝色并修正垂直居中。月历任务段按所属清单颜色生成背景和悬停对比色，无颜色清单保留默认蓝色；右上角为“新建 + 多周/4/5/6周选择 + 翻月/今天 + 更多”，只展示真实实现的多周能力，不放假视图类型。
- **验证结果**：Web Node **114/114**；真实 `C:\Chrome78\chrome.exe`（78.0.3904.108）生产包门禁 **366/366**，覆盖文件夹/归档、搜索页签与嵌入详情、双提醒创建、重复规则、月历侧栏/清单配色/顶部控件，CSP、异常、Promise rejection、console error/warn、HTTP ≥400 和网络失败均为 0。CSS 检查、vue-tsc、生产构建和 dist 合约通过。Windows 标准 CTest **10/10**；真实 Qt + 本机新版 Chrome 综合脚本通过，包含真实 Qt 一次创建两条提醒、日期清除、搜索详情、月历侧栏与拖改。局部证据留在忽略的 `.tools/`。
- **边界**：上述结果不代替 Linux 双基线、真实安装包、Chromium 86、银河麒麟 V10 SP1 或飞腾 ARM64 验收；未读取真实用户数据库或真实自启，未打印 token，未提交、未推送、未触发 CI。

### 6.11 完整提醒、清单复制、过滤器与附件（当前工作区）

- **数据与重复**：当前主线为 schema v9、备份 v5，提供 V7→V8→V9 逐级事务迁移和代表性旧库保留测试；旧 build/1.0.x 的 schema 10 不是当前主线祖先，未宣称支持。重复扩展至年、按星期、每 N 天/周/月/年、法定节假日/调休与艾宾浩斯，持续提醒沿用原生调度并在处理后确认停止。已有任务的日期、完整提醒数组、重复和持续开关共用一次 revision CAS 与事务，不再逐条立即写提醒。
- **清单与过滤器**：清单可在容器内置顶/取消置顶；整清单复制提供只复制未完成、全部保留完成、全部重置完成三种模式，一次事务重建分区、父子、检查项、标签、重复和独立附件副本，失败零部分写入。日历侧栏有清单/标签多选、内置与自定义过滤器及真实数量；普通/高级 AND/OR 条件树复用 `ViewDef/view_defs` 持久化，并可在搜索中继续应用和编辑。
- **附件与空白快添**：Web 详情和主工作区支持当前任务的文件拖放及多文件选择；精确上传路由接受 1 字节至 2 MiB 原始二进制，保留 Bearer/Origin/revision、严格文件名与 SHA-256/事务校验。OOXML 与 ZIP 的 MIME/受管后缀保持区分，真实图片仍按解码格式保存；附件点击由 Qt 按任务/附件 UUID 调系统默认打开器，不接收网页路径。全空且尚未创建的快添可直接离开，已有任务空标题仍阻止导航且不会发 PATCH/DELETE。
- **Web 与真实 Chrome 78**：Web Node **141/141**；类型检查、Chrome 78 CSS、Vite 生产构建及单份 ESM/dist/LocalWebServer 合约通过。最新严格生产 dist 在真实 `C:\Chrome78\chrome.exe`（`HeadlessChrome/78.0.3904.108`）门禁 **544/544**，覆盖日期/提醒/高级重复、清单置顶/复制、普通过滤器/高级过滤器、附件拖放与空白快添；CSP 违规、页面异常、Promise rejection、HTTP ≥400、资源失败和浏览器警告均为 0。局部截图已复核日期卡片、时间段、复制弹窗、过滤器、日历侧栏和附件区。
- **Qt/CTest 与真实联动**：最新 Windows 标准 `build-webui` CTest **11/11 suites**；定向结果为 TaskStore **83/83**、WebTaskApi **34/34**、LocalWeb **15/15**、FilterSpec **12/12**。原生 `QT_QPA_PLATFORM=windows` 的 WebDesktop **3/3** 与独立提醒窗口用例 **3/3** 通过。真实 Qt + 本机新版 Chrome 综合脚本最终通过，覆盖既有组织/日期/搜索/月历及本轮清单置顶/复制、过滤器重载、XLSX/ZIP 实际上传与受管文件 SHA-256、附件重载和空白快添/已有任务保护；全程临时数据库、隔离 QSettings 与合成内容。
- **验证中曾修正**：真实 Chrome 78 暴露复制弹窗 radio 被通用输入规则撑宽，已修复并复跑；附件联动脚本初版把 Vue 下一拍渲染当成同步、沿用了创建子任务前的父 revision，并在宽屏尝试点击隐藏的关闭按钮，均只修正测试脚本后重跑。此前原生 UI 全量曾出现一次既有 QWidget 析构阶段崩溃，后续连续运行和本次最终 CTest 均通过且未复现，不能据此宣称该偶发问题已定位修复。
- **仍未验证/未交付**：附件 opener 自动化使用注入函数捕获最终路径，没有实际启动 Excel；操作系统文件管理器到窗口的物理拖放、Windows/麒麟默认程序关联仍需手工 smoke。`build-webui/bin/kylinlist.exe` 因旧预览运行被 Windows 锁定，未结束进程或强行覆盖；最新应用已在 `build-s1-qt512/bin/kylinlist.exe` 成功链接。Linux 双基线、真实安装包/X11、银河麒麟 V10 SP1、飞腾 ARM64、Chromium 86 均未因上述 Windows/Chrome 78 结果视为验收。本轮未提交、未推送、未打 tag、未触发 CI。

### 6.12 智能清单图标光学校正与子任务色条（1.3.0 发布前）

- **“已贴桌面”图标**：`mobile-edit` 的实心图形几乎撑满 24×24 视框，和相邻智能清单图标相比视觉偏重偏大。`Icon.vue` 增加按名称的 `opticalScale`（`desktop: 0.9`），通过 `<use transform="translate(1 1) scale(0.9)">` 在固定 20px 布局盒内缩绘，不改变导航标签的 6px 间距和同轴位置；其他图标不变。
- **子任务色条**：任务行缩进改由 `--row-indent` 控制，`.task-row.child` 只设置缩进变量，`::before` 的 `left: calc(-4px - var(--row-indent))` 反向抵消，3px 清单色条始终与同清单父任务同一条左边线；行背景、文字和勾选框仍按 24px 子任务缩进。窄屏同样保持抵消关系。
- **验证结果**：Web 单元 **141/141**、CSS 兼容、类型检查、生产构建与 dist 合约通过；真实 Chrome 78 门禁 **546/546**（新增图标墨迹宽度/标签对齐与子任务色条位置断言，CSP/异常/失败请求均为 0）；真实 Qt + 本机 Chrome 综合联动通过。合成截图在忽略的 `.tools/evidence/final-two-fixes/`，确认了图标观感、标签对齐、父子同一条色条。
- **发布**：本改动与当前工作区一并提交到 `main`，随后打 `v1.3.0` 标签推送以触发正式发版；未读取真实用户数据或真实自启，未打印 token。

### 6.13 离线用户级安装器发布修复（1.3.0）

- **问题**：`v1.3.0` 标签流水线在 Linux amd64/arm64 的“无 root 用户级安装、升级、卸载”步骤失败。Windows x64 与两套 Linux 构建、CTest、系统 Qt 包和旧基线 bundle 构建均已通过；失败只发生在离线用户级安装器执行 `--check-ui` 时，Qt 平台插件加载失败并提示缺少 `libQt5XcbQpa.so.5`。
- **根因**：安装器 ELF 的 `DT_RPATH` 只直接覆盖自身链接的 Qt 库；Qt 构建产出的 `libqxcb.so` 带 `DT_RUNPATH=$ORIGIN/../../lib`，是按 Qt 原始前缀布局计算的，移到 `lib/kylinlist/plugins/platforms` 后找不到同目录的 `libQt5XcbQpa.so.5`。系统版与服务启动依赖 wrapper 的 `LD_LIBRARY_PATH`，不会暴露该问题；直接双击的离线安装器没有这层环境。
- **修复**：`packaging/user-installer/build.sh` 在链接安装器时用 `--no-as-needed` 显式预载随包的 `libQt5XcbQpa.so.5`，并校验 `readelf -d` 的 `DT_NEEDED` 与无 `LD_LIBRARY_PATH` 时 `ldd` 只解析到包内库。这样安装器不依赖终端环境或 wrapper 即可加载 xcb 平台插件。第二次标签流水线中，Linux amd64/arm64 的构建、CTest、系统包、bundle、无 root 用户级安装/升级/卸载与新旧 glibc 验证均已通过；Windows 在既有 `ui` 测试处无输出失败，正式 Release 尚未发布。

### 6.14 附件真实后缀与旧文件迁移（1.3.0 发布修复）

- **根因**：`attachmentRelativePath()` 将受管文件名生成为 `UUID_txt` / `UUID_xlsx`，`QDesktopServices` 直接打开该路径时，Windows 看不到真正的 `.txt` / `.xlsx` 后缀，只能弹出应用选择或交给错误程序。此前测试把下划线路径误当成正确后缀，因此没有覆盖系统关联语义。
- **修复**：新附件统一保存为 `UUID.txt` / `UUID.xlsx` 等真实后缀；元数据校验同时接受旧 `UUID_后缀`。打开旧附件时先校验大小与 SHA-256，再在同目录无覆盖改名、事务更新 `relative_path`，数据库失败会恢复旧文件名且不调用 opener；旧路径也能被整清单复制为新的真实后缀文件。历史 `UUID_old.txt` 取最后一段 `.txt`，不拒绝旧库加载。
- **验证**：Windows 完整 CTest **11/11 suites**，TaskStore **85/85**、WebTaskApi **34/34**，覆盖新后缀、旧 `.txt` 打开迁移、数据库失败回滚、旧附件复制及 Office/ZIP/图片路径。Web 单元 **141/141**，真实 Chrome 78 门禁 **543/543**；真实 Qt + 本机 Chrome 综合联动通过，隔离数据中的 XLSX/ZIP 文件名为 `UUID.xlsx` / `UUID.zip`。另用合成 `UUID.txt` 实际调用 Windows 默认打开器，Notepad 成功打开并已关闭测试进程；未读取真实附件或真实数据库。
- **发布状态**：附件修复目前只在当前工作区完成本地实现与验证，尚未提交、推送或重打标签；`v1.3.0` 正式 Release 尚未发布。

### 6.15 详情结构化编辑、标签、附件图标与子任务弹窗（当前工作区）

- **任务行对齐**：正文预览、重复、提醒、清单图标和日期文字统一为 18px 元信息行与 flex 垂直居中，移除清单图标的额外 2px 顶偏移。真实 Chrome 78 在普通宽屏测得各 SVG/文字中心差 0px，390px 窄屏可见元信息也全部在 1px 阈值内；既有父子任务 3px 色条同轴断言保持通过。
- **结构化正文**：新增 `MarkdownEditor.vue` 与 `web/src/markdown/`，以固定版本 ProseMirror/markdown-it 在构建期打入同一份离线 ESM。标题、粗体、斜体、删除线、行内代码、引用、无序/有序列表和 `- [ ]` 文档内检查项即时形成结构化节点；支持 history、普通输入撤销/重做、列表 Enter/缩进、检查项新行不继承完成态、中文 composition 期间暂停自动保存。鼠标和键盘选区都能打开浮工具；链接只允许 HTTP/HTTPS/mailto/合法 `kl:<UUID>`，HTTP(S) 新标签页带 `noopener noreferrer`，`kl:` 走应用导航。原始 HTML 保持惰性文本，图片 token 不生成网络 `<img>`。表格编辑、下划线、高亮和正文外链图片不在本轮能力内。
- **标签与附件**：详情内嵌 `TagEditor`，支持芯片删除、输入创建、已有建议、方向键、Enter/中英文逗号/分号、空输入 Backspace、粘贴拆分、大小写去重；`TagDialog` 复用同一控件与 revision 校验。附件按文本/文档/PDF/图片/音频/视频/压缩包/未知类型映射项目原始 glyph，Office/OpenDocument 扩展优先于 ZIP MIME。
- **子任务完整弹窗**：`SubtaskDetailDialog` 复用完整 `DetailPane` 和唯一草稿，按参考网页前端的 610×500px（水平居中、距顶部 10%）约束弹窗，窄窗限制宽高。通用表单样式不再套入标题和底栏；空正文不再命中全局列表空状态样式，点击留白将插入点放到标题下的首行。弹窗内返回和关闭先保存，冲突不关闭，父任务详情和行选中状态留在背后。格式入口改为横排图标，空附件区不占位，弹窗也能拖入文件。
- **清单底部小日历**：与参考页前端一致，悬浮或聚焦显出 36×12px 灰底白箭头，折叠时朝上、展开时朝下；没有悬浮能力的设备始终显示，独立月历侧栏不受影响。
- **Web 验证**：Node 单元 **167/167**；CSS 兼容、vue-tsc、生产构建与单 ESM/dist/LocalWebServer 合约通过。真实 `C:\Chrome78\chrome.exe`（78.0.3904.108）完整生产包门禁 **605/605**，包含弹窗和停靠详情排版一致性、父任务保留、空正文第一行的插入点、横排格式、弹窗附件拖入、390px 窄窗及小日历悬浮/键盘/双向箭头的回归。CSP、页面异常、Promise rejection、console error/warn、HTTP ≥400 和资源失败均为 0。中文自动保存与粘贴检查使用浏览器内合成事件，不是操作系统物理输入法或物理剪贴板验收。局部截图在忽略的 `.tools/chrome78-evidence/detail-alignment-20261227-final/`。
- **真实 Qt 与原生验证**：真实 Qt + 本机 Chrome 综合脚本通过，覆盖结构化正文保存/重载、浮工具、子任务弹窗、内联标签、附件类型图标及 `UUID.xlsx/UUID.zip` 受管文件；脚本与截图留在忽略的 `.tools/`。Windows 全量 CTest **11/11 suites**，定向 TaskStore **84/84**、WebTaskApi **34/34**。`test_webdesktop` **3/3**，新增 Web Markdown → 原生便签读取/预览 → 原生 Markdown 写回 → Web 快照一致的双向契约。全部只用临时数据库、隔离 QSettings 和合成内容。
- **许可与体积**：`THIRD_PARTY.md` 已记录 ProseMirror、markdown-it 及实际运行时传递依赖的锁定版本、版权和 MIT/BSD-2-Clause/PSF-2.0 正文；目标机不需要 Node/npm。当前单份 JS 约 1.16 MB（gzip 约 399 KB），保留 Vite 大 chunk 警告，没有用提高阈值隐藏。
- **仍未覆盖/未交付**：操作系统物理 IME/剪贴板、Chromium 86、Linux 双基线、新一轮 CI、真实安装包/X11、银河麒麟 V10 SP1 与飞腾 ARM64 不因上述 Windows/Chrome 78 结果而视为验收。当前工作区未提交、未推送、未重打标签，`v1.3.0` 正式 Release 仍未创建。

### 6.16 详情工具条、正文标签与日历视图

- **详情工具条**：停靠详情与弹窗复用带当前格式反馈的分组控件，选区浮层优先放在文字上方，下方为备用。底栏提供段落、格式、列表、日期/时间、链接、代码、引用、附件及专注编辑。下划线和高亮使用原生便签已有的固定 `<u>` / `<mark data-color="…">` 存储语法，非白名单 HTML 保持惰性。
- **正文标签**：`#` 在正文唤出候选，不另设 detail 标签输入框。`pinyin-pro` 3.27.0 随单 ESM 离线打包，用于原名之外的拼音和首字母匹配，不访问在线服务；无命中可创建。已选标签与正文作为同一份 revision 草稿保存和恢复，无数据库迁移。
- **日历**：视图菜单切换日、周、月、年、日程及多日、多周；多周 4/5/6 继续使用现有显示设置保存，2/3 周仅对当前日历会话生效。更多菜单提供日历内搜索、已完成与周末显示切换及刷新。
- **本轮验证**：Web 单测 **191/191**；Chrome 78 CSS 检查、vue-tsc、生产构建、单 ESM/dist 合约通过。真实 `C:\Chrome78\chrome.exe`（78.0.3904.108）生产门禁 **632/632**，CSP、页面错误及失败请求均为 0。已复核选区上方避让、颜色盘、底栏单排、`#cai`/`#ce` 和日历菜单的局部截图，留在忽略的 `.tools/chrome78-evidence/editor-calendar-20261227-final/`。Windows CTest **11/11 suites**，新增覆盖一次 PATCH 同时保存正文与标签并在原生便签预览下划线、高亮。未在麒麟 ARM64 真机复测。
- **离线体积**：含拼音词典的单份生产 JS 约 1.51 MB（gzip 约 552 KB），保留 Vite 大 chunk 警告。未提交、推送、打标签或发版。

### 6.17 正文列表、彩色标签、原生便签与提醒（当前工作区）

- **Web**：恢复编辑区无序列表圆点、嵌套空心圆及有序编号，检查项只画复选框。标签按归一化名称稳定分配亮／暗色对；详情把可移除标签和圆形 `+` 放在正文下方、附件上方。`+` 和正文 `#` 共用筛选与创建逻辑，打开或取消 `+` 不改正文。任务行最多露出两个标签，窄行仅给实际显示的标签或 `+N` 留宽。
- **原生便签**：复用 Qt Markdown 编辑器和格式工具，仍与 Web 共用 `body_markdown`，但不嵌 WebView。六色和窗口层级保存在桌面投影，不改变任务列表置顶；关闭投影与移入回收站为两个动作。桌面便签可修改完整起止日程和多提醒，确认时在 `TaskStore` 中按版本校验后一次保存；未改提醒保留 UUID 与投递状态。无 schema 变更，不恢复旧 Qt 主面板。
- **原生提醒**：标题半粗、日程说明小号、操作按钮常规字重；按实际内容宽度省略长标题，保留完整可访问名称，不改提醒调度。
- **验证**：Web 单测 **192/192**，CSS 兼容检查、vue-tsc 和生产构建通过。真实 `C:\Chrome78\chrome.exe`（78.0.3904.108）生产门禁：亮色 **644/644**，暗色偏好 **645/645**，两次均无页面告警。已核对圆点、彩色标签和宽窄任务行的局部截图。Windows Qt 5.12.8 全量 CTest **11/11**，`QT_QPA_PLATFORM=windows` 的 `test_webdesktop` **3/3**，使用临时数据验证便签写回、颜色与层级重开、跨日 `00:00`、多提醒、取消/清除和版本冲突。已核对原生六色托盘、置顶提示、更多菜单、日程和亮暗提醒卡的局部截图（忽略的 `.tools/native-note-signoff/`）。未在银河麒麟 ARM64 真机复测；未提交、推送或发版。

### 6.18 清单多视图、任务树与紧凑便签（当前工作区）

- **任务树与拖放**：分组和排序先处理根节点，子树按真实兄弟顺序展示。手动排序仅在合法兄弟域内写入；日期、优先级分组及固定排序不显示手动插入线。向右归入在合法时移动整支，置顶手排不写普通顺序或优先级。后端校验捕获的 `dropVersion`，在同一事务写入顺序和关系。
- **每清单独立视图**：更多菜单提供列表、看板，切换保留详情和草稿。看板列内快添、编辑与跨分区移动使用真实分区；跨清单移动仍由菜单处理。视图偏好只写本机设置。时间线视图曾在该阶段实现（日／周／月刻度、翻段、按日拖移与边界调整），随后按最终决定整体删除，旧偏好按 §6.19 兼容。
- **编辑与便签**：Web 任务详情和原生便签的行加号复用当前行的格式命令，只有宿主具备的插入动作才显示。标签改为淡底深字；新便签使用 240×215 逻辑像素、悬停顶栏和两排六色托盘，已有几何和颜色保留。
- **存储**：主线 v5–v9 可级联升级至 schema 11，旧分支版本 10 拒开且原文件不变；备份 v6 保存独立置顶序，仍可读 v2–v5。本机视图偏好不随任务备份导入或导出。
- **Web 验证（时间线删除、看板布局重做之前）**：244 个单测通过；通过 CSS 兼容、类型检查、生产构建和单 ESM 合约。真实 Chrome 78 生产包门禁浅色 654/654、暗色系统偏好 655/655，均无页面警告或失败请求。任务树 24/24、看板／时间线 25/25 定向检查通过；覆盖任务树折叠和合法落点、陈旧版本拒绝、整支跨分区、子任务拖到列空白零写入和时间条改期。局部截图在本机忽略目录 `.tools/chrome78-evidence/tree-views/`。这些计数不代表删除时间线后的现状，后者见 §6.19。
- **Windows Qt 5.12.8 验证**：CTest 13/13 套件通过，含 schema 11 数据迁移与备份回归。原生 `windows` 平台的 `test_lineplus` 17 项通过、无跳过，`test_webdesktop` 3 项通过；已核对隐藏／悬停顶栏、两排六色托盘、更多菜单、窄窗日期和行菜单在浅／深背景下的局部截图（`.tools/tree-native-evidence/`）。测试使用隔离设置和合成数据，不代表银河麒麟 ARM64 真机验收。

### 6.19 删除时间线、旧偏好兼容、看板独占工作区与浮卡详情（当前工作区）

- **删除时间线**：`TimelineView.vue`、`timeline.ts`、`timeline.css` 和独占的 `timeline.test.mjs` 已删除，清单更多菜单只剩列表／看板，`icons.ts` 去掉 `viewTimeline` 映射；原生 `EntityCommands` 中只为时间线保留的 `ViewTime`／`view-timeline` 占位一并移除。日历、任务树与拖放、共享图标不受影响（活动日志仍用原始 `timeline` 图标，`IconData.gen.cpp` 未改）。
- **旧偏好兼容（服务端）**：`/view-preferences` GET 只整理响应副本：旧的 active `timeline` 或任何未知 `mode` 读作 `list`，`views` 只返回 list／board 的选项集；不调用 `setViewPreferences`，存储里的原始值一个字节都不改。PUT 的 `view` 与 `mode` 只接受 `list`／`board`，其余 400 且不落盘；只改 `order`／`group` 时基于原始存储合并，保留原始（可能是旧 timeline 的）`mode`，也不清理 `views.timeline`；只有显式切换视图才写入新的 `mode`。不改 SQLite、任务或备份。
- **旧偏好兼容（Web）**：`api.ts` 的 `ViewMode` 收窄为 `list | board`，`viewPreferences()` 在 API 边界按同样规则归一化；`tasks.ts` 的 `viewMode` 对非 `board` 一律取 `list`，因此 `viewOptions` 沿用列表视图自己的分组／排序，不会拿到旧时间线的选项。搜索范围仍固定列表且不写偏好。
- **看板独占工作区**：分组（看板）模式不再渲染右侧停靠详情列和详情分隔条，不占列宽预算；列表、月历保持原有停靠行为。看板整板横向滚动、各组内容独立纵滚，末列与右留白都能滚到，窄窗不强行把所有组挤到屏内。
- **浮卡详情**：点击卡片正文或键盘打开按钮时复用同一个 `DetailPane`，不另做编辑器；完成、改日期、折叠子任务等独立操作仍直接执行。浮卡为有限宽高（`boardDetail.ts`：400×328，视口 ≤680px 时 480×560 并加遮罩），优先放在卡片右侧 12px，放不下翻到左侧并夹在窗口内。关闭、换卡、切视图沿用现有保存校验，保存失败留在原任务；普通切入分组不因已有选中而自动弹窗，打开或关闭浮卡不改变看板宽度和滚动位置。
- **分组间距与菜单层级**：常规列宽 264px、组间距 22px，卡片间距 8px；同一任务的后代缩进收在父卡内，列内快添跟着本组内容滚动。排序／分组、视图及各组“更多”菜单使用 `Popup` 的 `viewport` 模式，脱离分组滚动裁剪和列头层叠，不靠调大整列 `z-index`。
- **验证状态**：Web 单测 236/236，CSS 兼容、类型检查及生产包合约通过；Chrome 78.0.3904.108 生产包门禁在浅色与深色系统偏好下分别通过 708/708 和 709/709，核对了卡片间距、最右分组、菜单命中、浮卡翻转及窄窗布局。Windows Qt 5.12.8 构建和 CTest 13/13 通过，包括旧偏好回退且不回写、拒绝保存 `timeline`。未在银河麒麟 ARM64 真机验证，未提交、推送或发版。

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
- **用户安装版更新体验**：不支持在线更新的旧用户版需先手动升级一次：下载 `user-bundle.tar.gz`、解压并双击包内图形安装器。新版用 v1 清单独立可选的 `userBundles` 下载同架构用户包，经确认、保存和复验后由独立助手安装；详见[更新说明](updates.md)。
- **真机摆渡与双击实测（用户执行，agent 提供步骤）**：FAT32/exFAT U 盘不保留 Linux 可执行位，直接解压 tar.gz 到 FAT32 分区会丢 `+x`。要在说明里写清：在麒麟本机 ext4 文件系统（如下载目录、桌面所在 home 分区）里用文件管理器右键解压，再从解压目录双击 `安装麒麟清单`；如果解压出来没有执行权限或麒麟安全中心拦截未信任程序，如实记录现象再针对性解决（例如 tar.gz 内再包一层保留权限的安装器、或提供带签名的包格式），不要要求用户长期依赖 `chmod +x` 和终端。

### 7.3 功能对齐缺口（WebUI 完全能用、可以删旧面板之前必须补齐）

对照 `docs/webui-desktop-plan.md` 的“完整交付检查”和旧 Qt 功能，当前 WebUI 只完成了核心任务链路，缺口如下（按建议实施顺序）：

1. **撤销与反馈（基础闭环已完成）**：Web 已有全局短时 Toast，悬停暂停计时；完成、放弃和移入回收站后用返回的最新 `revision` 发独立反向命令，成功才关闭提示，失败保留提示并显示错误。重复任务撤销完成继续由 `TaskStore` 处理下一实例。旧 `ToastIsland` 的最终删除仍需等全部迁移完成。
2. **数据层原子命令的 API 暴露**（`TaskStore` 大多已有现成方法，工作量主要在 HTTP 参数校验、revision/权限语义和前端拖拽交互）：
   - **手动排序与拖放（同清单基础已完成）**：Web 默认排序可拖放并调用 `/tasks/{id}/drop`，后端复用 `TaskStore::moveEntityForDrop` 原子落库，刷新保持顺序，且有 `test_webtaskapi` 与 Web 测试。关联主任务已复用 `targetParentId` 和完整目标顺序；时间分区、置顶区、脱离父级以及更多旧拖放落点仍待迁移。
   - **文件夹、分区与清单外观（基础闭环已完成）**：Web 已支持文件夹新建/改名/删除、清单归属、直接色块/40 色/HSV 自定义颜色与图形化 Emoji 选择器、分区新建/改名/删除及任务分区分配；删除只解除组织关系，不删除任务。`createFolderFromLists` 与清单/文件夹拖放排序（`moveList`）仍待补齐。
   - **自定义智能清单与可见性**：`SmartListSettingsWidget.cpp`、`ViewSpec` 里的过滤/隐藏配置（旧测试 `smartListVisibilityModes`、`hiddenSmartListDoesNotBlockExplicitTaskNavigation`）。至少保证“隐藏某个智能清单入口不妨碍从托盘/提醒深链定位该任务”（`launch.ts` + `tasks.ts` 的 `launchId` 目前会切到 `list:<id>` 或特殊 scope，要测隐藏视图下的深链）。
   - **标签视图**：左导航按标签聚合（`IconData.gen.cpp` 有 `sidebar-tag` 图标）和标签筛选；目前只能在详情里编辑标签文本和全局搜索标签。
   - **移动任务、任务/笔记转换与关联主任务（本轮已完成）**：右键移动清单与详情共用搜索和文件夹提示；新增原子 `duplicate` / `convert` API 与共享标签编辑器；`ParentPickerDialog` 复用完整 `/drop` 快照，排除自身、当前父级和后代。转笔记只暂停并隐藏日程、提醒和重复，底层字段保留，转回恢复；有父级或任意子实体（含回收站）时禁止转笔记。
   - **子任务树与折叠**：当前 `DetailPane` 只平铺直接子任务，`TaskPane` 只对 `task.parentId` 加 `.child` 左缩进，没有父子树折叠、拖拽改层级（`taskHierarchyGeometryAndCollapsing`）。
3. **Markdown 与图片附件剩余项**：Web 正文已改为离线 ProseMirror 结构化编辑，并与原生便签共用 `body_markdown`，不再采用 `textarea + 标记插入`（见 §6.15）。当前明确未支持表格编辑和正文外链图片；下划线与高亮见 §6.16。Markdown 表格按普通文本保留，粘贴富 HTML 只取纯文本。`kl:` 已在 Web 内接管导航，但原生预览的动态目标标题、断链状态和悬浮预览尚未完整移植到 Web。附件上传/列表/真实后缀/系统打开已完成，**预览、删除与下载仍待补**；后续图片预览若用带 Bearer 的 `fetch` 转 Blob，需要单独评估 `img-src blob:`、对象 URL 生命周期和真实 Chrome 78，不能直接 `<img src>` 假定会带 Authorization，也不能放开任意路径读取。
4. **活动日志（Activity Log）**：`TaskStore` 有 `m_journal` 活动事件（`exportBackup` 已导出 `m_repository.allEvents`），`ActivityLogDialog.cpp` 是旧展示窗口（在 fixtures 里）。Web API 没有暴露日志查询，需在 API 加分页/按任务过滤的只读接口 + Web 弹层。
5. **设置、备份恢复、统计、更新入口（自启基础已完成，其余待做）**：
   - Web 功能栏已有“设置”对话框和登录自启开关，后端通过注入的平台处理器调用 `Autostart`；隔离运行不读取真实状态并拒绝修改。路由、前端和隔离保护已测，**未触碰真实 Windows Run 键，Linux Autostart 也尚未实跑**。
   - 显示已完成、显示说明和侧栏显隐已持久化到旧 QSettings 键；默认便签图层、智能清单可见性、Web 内备份/统计/更新入口仍未完成；统计、备份恢复和检查更新目前继续由托盘原生对话框承载。
6. **快捷键与可访问性对齐**：对照 `TaskPanel.cpp` 和旧测试（`Space` 完成所选任务、`Enter` 打开详情、方向键导航、搜索框快捷键、`Esc` 层级返回——注意有对话框/菜单打开时 `Esc` 先关浮层不要直接关掉整个详情草稿）。避免拦截浏览器 `Ctrl+N`/`Ctrl+W` 等保留组合键。
7. **原生便签与小组件**：`NoteWidget` 仍是单项桌面便签，`TodayWidget` 已扩为可切换清单的独立原生小窗（见 §4.3）。原生窗口层级、拖动、缩放的银河麒麟 ARM64 验收以真机窗管为准。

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
2. **补最影响日常使用的缺口**：标签视图、子任务树折叠与更多拖放落点 → Markdown 剩余能力（动态内链标题/悬浮预览、表格等，按需）与附件预览/删除/下载 → 活动日志 → Web 内备份/统计/更新入口（§7.3）。结构化 Markdown 基础编辑、原生便签双向 round-trip、附件上传/真实后缀/系统打开已完成，见 §6.15。
3. **补齐安全与生命周期边角**（§7.4）和安装器细节（§7.2），把网页快捷键和细节交互对照 `be520b8` 的旧 Qt 源码逐项过一遍，界面继续以滴答网页版实测为准、图标只用 `IconData.gen.cpp` 原素材。
4. **按 §7.5 迁移测试、物理删除 29 个旧面板源码和 `kylinlist_ui_fixtures`**，同步清理 QSS、文档和 README 截图/说明；全量 CTest（offscreen + 原生平台）、前端测试、真实浏览器联动、Linux 双基线 CI 全绿。
5. **交给用户在旧麒麟真机做离线安装与使用验收**（先备份原有数据；用 home 分区 ext4 目录解压 `user-bundle.tar.gz` 双击 `安装麒麟清单`；核对默认浏览器 Chromium 86 下页面、中文输入法、提醒弹窗在关闭浏览器后独立置顶弹出、原生便签、开机自启与卸载保留数据），再请用户确认合并与打 tag 发布。未经用户允许不 push、不合并、不发 Release。

---

## 10. 附录：可直接复制给下一个 agent 的交接提示词

见同目录 [`webui-desktop-next-prompt.md`](webui-desktop-next-prompt.md)。以下附最初交接提示词作为历史快照；**当前分支为 `main`，最新实现、测试计数和发布状态一律以 §6.15–§6.19 与实际 Git 状态为准，不要按快照里的旧分支名或旧计数操作。**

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
