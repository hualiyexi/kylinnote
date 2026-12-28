# 下一个 agent 的交接提示词

> **历史文档（2026-12-28 标记，请勿再复制使用）**：下面的提示词针对更名前“麒麟清单 / KylinList”WebUI 重构阶段，引用的分支 `refactor/webui-desktop`、旧构建路线与旧身份均已过时。新会话应直接阅读根目录 `AGENTS.md` 与 `README.md`，不要把这段提示词交给 agent。正文保持原样，仅供追溯。

直接复制下面整段给新会话即可（同样内容也已附在 `webui-desktop-handoff.md` 末尾）：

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
