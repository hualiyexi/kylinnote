# 银河麒麟开发与兼容性基线

更新日期：2026-12-28。KylinMemo（麒麟备忘录，产品标识 `kylinmemo`）是个人自用应用，日常开发沿用下述固定构建环境，新路线的实际验证状态以本文“已经验证的结论”一节为准。1.3.1 起由"麒麟清单 / KylinList / `kylinlist`"整体更名，并改为下述单次构建路线。

**日常兼容性策略：Linux 的 arm64、amd64 各自只在 Ubuntu 16.04 LTS（Xenial）容器中用发行版 Qt 5.5.1 / GCC 5 / glibc 2.23 构建一次，源码保持 C++14；产出复用系统 Qt 的小包，并由同一份 deb 派生不含 Qt 的用户级包。Ubuntu 20.04（Focal）容器只做运行时第二次冒烟，不再编译，也不再从源码构建 Qt。Windows 保持 Qt 5.12.8 / MinGW 7.3。** 按目标 CPU 架构原生编译；构建、CTest 和安装启动检查由现有脚本与 CI 完成。

## 固定基线

| 项目 | 当前选择 |
|---|---|
| 主要使用目标 | 银河麒麟桌面操作系统 V10 系列（含 Python 3.5.x 用户态的早期 V10），飞腾 FT-2000，ARM64 |
| 旧版麒麟系统基线（既定事实） | 目标旧版银河麒麟（预置 Python 3.5.x）以 **Ubuntu 16.04 LTS** 为系统基线（glibc 2.23 档位）；这是既定事实，不作为待验证假设或“约 16.04”推测处理 |
| Linux 构建环境（唯一一次构建） | `ubuntu:16.04`（16.04 LTS / Xenial）容器，glibc 2.23，GCC 5，发行版 Qt 5.5.1（`qtbase5-dev` 等系统包，不从源码构建） |
| Linux 运行时第二次冒烟 | `ubuntu:20.04` 容器（glibc 2.31），只安装并启动产物，不编译 |
| Qt 构建版本 | Linux 5.5.1（Xenial 发行版）；Windows 5.12.8 |
| 源码基线 | C++14、Qt Widgets；新增 API 必须同时能在 Qt 5.5.1 与 Qt 5.12.8 下编译 |
| Linux 桌面路径 | X11，沿用现有托盘、输入法和窗口集成 |
| Windows 用途 | Windows x64 上的开发预览、辅助调试；MinGW 7.3 |
| Linux 安装包（系统 Qt） | `kylinmemo_<版本>_<架构>.deb`，要求目标机已有 Qt 5.5.1 及更新的 Qt 5 运行库与插件 |
| Linux 安装包（用户级） | `kylinmemo_<版本>_<架构>_user-bundle.tar.gz`，由同一份 deb 派生；**不含 Qt 库与插件，同样依赖目标机系统 Qt**；图形安装、无需 root |

旧版麒麟的 Ubuntu 16.04 LTS 基线依据其预置默认 `python3` 为 Python 3.5.x（Ubuntu LTS 中默认 Python 3 为 3.5 的是 16.04 LTS）。后续判断旧版麒麟的系统库、glibc 与依赖下限直接以 Ubuntu 16.04 LTS 为前提；只有具体小版本补丁号、内核或个别软件包精确版本等未实机读取的细节才单独标未核实，不把既定基线降级为假设。

为什么改为发行版 Qt 5.5.1：用户提供的运行库清单里，旧版麒麟（既定 Ubuntu 16.04 LTS 基线）是 Qt 5.6.1 + fcitx 1.0.5 / glibc 2.23，SP1 是 Qt 5.12.12 + fcitx 1.2.4 / glibc 2.31。设计目标是利用 Qt 5 在同一大版本内向后二进制兼容：针对其中最旧的 Qt 5.5.1 链接的程序应当能在 5.6.1 和 5.12.12 上运行，针对 glibc 2.23 链接的程序应当能在 glibc 2.31 上运行。目前实际验证过的只有 Ubuntu 容器运行时（16.04 的 Qt 5.5.1 与 20.04 的 Qt 5.12.8），麒麟厂商自带的 Qt 运行库尚未实测。因此在 Xenial 中针对发行版 Qt 构建一次，系统 Qt 小包以同时覆盖旧机和新机为目标，不再需要在旧容器里从源码编译 Qt 5.12.8。代价是源码的 API 下限从 5.12.8 降到 5.5.1：新增代码不能使用 Qt 5.6 以后才有的类和函数，CI 的 Xenial 构建会直接拒绝。

没有 root、或双击 deb 图形安装失败的旧机，使用由同一份 deb 派生的用户级包：它只包含程序、更新助手和网页资源，用 `dpkg-deb` 解包后重新打包，**不携带任何 Qt 库、插件或 `qt.conf`**，因此完全沿用目标桌面的系统 Qt 与输入法模块（旧机 fcitx 1.0.5、SP1 fcitx 1.2.4）。解压后双击图形安装器装到 `~/.local/opt/kylinmemo/`；图形安装器本身也链接系统 Qt。目标机缺少 Qt 时，1.3.1 起不再提供自带 Qt 的离线包。旧系统桌面的时区数据由系统 `tzdata` 提供，`QTimeZone("Asia/Shanghai")` 需要该基础包存在。Windows 开发机通过 Docker 的 Linux 环境完成 deb 构建，无需在麒麟虚拟机里开发。

ARM64 和 x86_64 共用源码，分别编译。`--arch` 用于核对构建架构，不能把 x86 程序转换成 ARM 程序。Windows 本地 Docker 可借助模拟运行 ARM64 容器；GitHub CI 为 ARM64 和 amd64 分别使用对应的原生 runner，先在 Ubuntu 16.04 中构建，再分别在独立容器中做安装启动验证。沿用编译器的默认架构选项，不添加 `-march=native` 或针对更新 ARM CPU 的指令集要求。

## 目标机清单（用户提供，不是实测）

旧版银河麒麟以 **Ubuntu 16.04 LTS** 为系统基线是既定事实（见上）；下表运行库版本来自用户提供的清单与此前反馈，不是 1.3.1 产物的验收记录。

| 目标 | Qt | 输入法框架 | glibc | 说明 |
|---|---|---|---|---|
| 旧版银河麒麟 V10（以 Ubuntu 16.04 LTS 为既定基线，预置 Python 3.5.x） | 5.6.1 | fcitx 1.0.5 | 2.23 | 用户曾反馈：更名前旧路线的系统 Qt 包无法启动；双击 deb 图形安装失败、`sudo dpkg -i` 成功且原生程序可运行。图形安装失败原因未知 |
| 银河麒麟 V10 SP1 | 5.12.12（`5.12.12+dfsg-0kylin1k1.54`） | fcitx 1.2.4 | 2.31 | 更名前旧路线的系统 Qt 小包曾在 SP1 2503 x86_64 虚拟机实测可用 |

以上版本号来自用户提供的清单与此前反馈，不是 1.3.1 产物的验收记录；1.3.1 的新构建路线尚未在上述任何虚拟机或真机上运行，飞腾 FT-2000 真机也未单独确认机型。不把构建基线当成实测版本。

## 已经验证的结论

### 1.3.1 验证记录

下表记录实际验证进度。**已填写的既有测量（含 CTest 次数、ZIP/包体积与 SHA-256、Windows/ARM64 与运行时冒烟、Chrome/WebUI 结果、Python 测试结果等）均为新 logo/默认品牌、头像与托盘偏好、自动导入等本轮变更之前的本地运行与构建结果（pre-logo / pre-automatic-import 证据）**，多数可在 `.tools/` 对应日志核对；本轮新增结果在对应行注明。当前本地最终证据：Web 组合（`npm test` 239/239、生产构建、Chrome 78 浅 749/749 / 深 750/750）通过；Windows 最终聚合 CTest **14/14** 通过（首次 13/14 的 schema v6 发布重命名问题已定位修复，作为历史记录保留在下表）。GitHub CI 三目标运行与麒麟/飞腾真机试用尚未取得，不以本地结果代替 CI 或真机验收。

| 验证项 | 环境 | 结果 |
|---|---|---|
| Windows 聚合 CTest（14 套，含 `legacyimport` / `lineplus`） | 本地 Windows Qt 5.12.8 / MinGW 7.3 | **14/14 通过**（95.57 s）；见 `.tools/kylinmemo-131-final/windows-fixed-ctest.log`。Actions [#52332848241 的 Windows 作业](https://github.com/hualiyexi/kylinnote/actions/runs/52332848241/job/161856117866) 也通过 14 套 CTest，并生成 Setup EXE，验证了安装、隔离启动、卸载和用户数据保留。该次运行的 Linux 作业未通过。 |
| Xenial amd64 完整构建与 CTest（含新图标与自动导入） | 本地断网 Xenial，Qt 5.5.1 / GCC 5.4 / CMake 3.5.1 | 所有默认目标编译成功；**13/13 通过**（30.20 s，`-j8`）。媒体像素测试使用现有 Qt 5.5 兼容函数，颜色断言不变。日志 `.tools/qt55-test-fix-verify/logs/ctest-all.log`；本次本地复验不含重新打包。 |
| Windows 首次聚合 13/14（已定位修复，历史记录） | 本地 Windows 首次组合（同一 TEMP/TMP） | **首次失败处置**：合成迁移 schema v6 发布步骤失败一次，复现为同一 TEMP/TMP 下 Windows 非替换 `MoveFile` 的共享/访问拒绝；修复为仅对 sharing/access-denied 错误做有界、可取消重试，并保留暂存与源锁。定向 schema v6 **30/30** 通过（含 3 次实际观察到 error5 后由重试恢复）；确定性 Win32 sharing32 用例（释放后导入、取消/空目标保持、并发目标不被覆盖）通过，定向测试全部通过 |
| 自动导入器最终应用与定向 CTest（`legacyimport`） | 本地：Windows Qt 5.12.8；Xenial amd64 Qt 5.5.1（离线） | **通过（局部/低层）**：最终导入器应用与定向 CTest 通过，覆盖合成旧库 schema v5–v9 与 v11、失败/取消/附件检查；Windows 日志 `.tools/legacy-import-qt512/Testing/Temporary/LastTest.log`（24 个 QtTest 用例通过） |
| Linux 新可执行文件（合成 HOME）后台暂缓与隔离冒烟 | 本地（合成 Linux HOME） | **通过（局部/低层）**：真实新可执行文件在合成 Linux HOME 下，`--background` 遇旧库候选暂缓且不创建目标数据目录；隔离 `--smoke-test` 不改变旧 sentinel 文件 |
| Xenial 真实前台首启对话框与“导入”确认端到端 | 离线 Xenial Qt 5.5.1 Xvfb（本地容器，非真实麒麟） | **通过**：真实前台对话框经真实 XTEST 点击 `导入` 后完成导入：新库 schema v11，任务/正文与附件元数据匹配；被引用附件与嵌套隐藏孤儿文件均已复制；源数据库与 `attachments/` 字节级不变，旧程序锁已释放。此前 Escape 与默认 Return 不导入（目标目录不存在、旧库不变）亦已验证；**不代表真实银河麒麟实测** |
| 托盘/品牌原生 Qt 测试 | 本地（offscreen + windows） | **`branding` 40 个用例通过**（offscreen + windows）；`webdesktop` 验证原生托盘菜单行为、存储、键盘操作与窗口图标不变；**托盘默认跟随白标**（白标自定义 Logo 优先） |
| Chrome 78 静态下载站点夹具（最终素材后） | 本地真实 Chrome 78.0.3904.108 | **通过（局部/低层）**：静态下载站点夹具通过（品牌麒麟备忘录，v2 清单命中 1、v1 命中 0，6 个下载链接，2 个用户级包选项，未提 bundled-qt）；证据 `.tools/kylinmemo-131-final/site-chrome78.log`；不是全量 Chrome 78 验证 |
| Windows x64 全部 CTest（pre-logo / pre-automatic-import 测量：当时 12 套共用 + Windows 专用 `lineplus`，共 13 套） | Qt 5.12.8 / MinGW 7.3，含 Branding 退出清理的最终构建（本地） | **13/13 通过**（81.72 s）；部署后默认图标与自定义 SVG 品牌冒烟均退出码 0（损坏品牌配置回退也退出码 0），品牌探针确认加载 `qsvgicon.dll`；日志 `.tools/win-exec-val-20261228/final-build-branding.log`；CI Windows 作业待验证 |
| Windows 部署后便携冒烟（`build-windows.ps1` 部署目录 `--smoke-test`，pre-change 产物） | 本地（pre-change 最终构建） | **退出码 0**；便携 ZIP **19,087,960 字节**，SHA-256 `6cd0c08a4b723b7978e51a1c0c3823e9a6e3731c2ce26e207390bf0f76f0cbd7`（证据 `.tools/win-exec-val-20261228/final-dist-r3`）；本地**未运行** Inno Setup，安装 EXE 未在本地构建、由 CI 生成，待验证 |
| Windows 重跑便携包装与自身 GUI 启动/退出（与 pre-change 产物分开） | 本地 Windows 重跑 | **通过**：便携 ZIP **19,107,319 字节**，SHA-256 `757ee55bb1e03e279e9f0e16586106922e121f3423922175c875f8cc84117233`；自身 GUI 启动/退出退出码 0；输出 `.tools/kylinmemo-131-final/windows-dist/`，日志 `.tools/kylinmemo-131-final/windows-portable.log`；**本地未运行 Inno Setup**，安装 EXE 未在本地构建；与上方 `.tools/win-exec-val-20261228/final-dist-r3` 的 pre-change 产物分列，不混用 |
| （pre-logo / pre-automatic-import 证据）自动导入实现前的手工复制路径本地合成冒烟（含任务与附件的合成库，非真实用户数据） | Windows 本地部署版程序（源库 schema v11） | **A 组（只复制主 DB）**：任务行与附件元数据行保留，但附件字节文件不存在，判为不满足（证明只搬主库不够）；**B 组（主 DB 改名 `kylinmemo.db` + 整个 `attachments/` 原名复制）**：附件大小/SHA-256 一致，DB 字节未变，`integrity_check` 与 `foreign_key_check` 通过，`application_id`、`user_version=11`、schema 均不变，任务行保留，原旧库哈希未变，部署冒烟与直接打开共 4 次全部通过。证据在 `.tools/migration-smoke-20261228-2024/result.json`；未覆盖 v5–v9 在复制件上的升级，麒麟未测；自动导入器本轮局部结果见上，Windows 最终组合 14/14 见上 |
| 用户级安装器“活跃进程”检查套件（`transaction.sh` 的 `/proc/<pid>/exe`） | ARM64 QEMU 模拟 | **受阻**：QEMU 下 `/proc/<pid>/exe` 暴露的是模拟器而非被模拟的 `kylinmemo` 二进制，规范化的完整套件在 Xenial 与 Focal 均 **rc=1**（预期的拒装步骤变成意外成功）。另行只运行**实际归档场景（不含合成场景）**的 **real-archive-only 子集**（复用测试框架函数与真实归档段，跳过全部合成场景）在 Xenial 与 Focal 均 **rc=0**（系统 Qt GUI、应用启动、重装与卸载通过），该子集**不是**完整规范套件。生产代码与守卫保持原样（仅此 QEMU 模拟限制下的说明），原生 ARM 上的规范套件仍待运行 |
| Linux 当前期望 CTest 套数（Xenial 单次构建内） | `tasks` `ui` `updates` `stats` `branding` `localweb` `webtaskapi` `todaywidget` `autostart` `webdesktop` `filterspec` `storage_v11` `legacyimport` | 当前代码期望 **13 套**（12 套共用 + `legacyimport`，无 Windows 专用的 `lineplus`）；本轮 Linux 完整组合未在本表记录，定向结果见上方导入器与 Xenial 对话框行；下面历史实测行保持当时 12/12；离屏测试的字体目录由 CMake 配置阶段准备 |
| WebUI 前端测试与生产构建（Node 22.23.4，本轮组合） | 本地 | **`npm test` 239/239 通过**；生产构建（CSS/语法/严格 CSP）通过；CI 作业待验证 |
| Chrome 78 运行时门禁（`CHROME78` 已配置时，本轮最终素材） | 本地真实 Chrome **78.0.3904.108** | **浅色 749/749、深色 750/750 通过，零警告/错误**（证据 `.tools/chrome78-avatar-evidence-run.log`、`.tools/kylinmemo-131-final/chrome78-dark.log`）；确认本地内置黑/白/朱砂红头像可选、刷新保持、已上传保留及“已上传”切换、恢复默认；CI 门禁仅在配置 `CHROME78` 时运行，待验证 |
| 发布工具 / 统计 / 生成器 / 下载打包器 Python 测试 | 本机 / Linux 容器 / WSL（日志 `.tools/final-amd64-verify/logs/python-tests.log`） | 更名后：生成器 65、publisher 120、fetch 58、package 15、stats 69 **全部通过（共 327 项）**；CI 待验证 |
| amd64 唯一一次构建与 CTest | Ubuntu 16.04 容器，发行版 Qt 5.5.1 / GCC 5.4 / CMake 3.5.1 / glibc 2.23（含 Branding 退出清理的最终本地构建） | **CTest 12/12 通过（209.23 s）**；`kylinmemo_1.3.1_amd64.deb` **2,637,760 B**（SHA-256 `c9776a1b30f4c7d58e36a1dcb851ac0fe22ae2f433585bdfa7936f0f008ee16a`），`kylinmemo_1.3.1_amd64_user-bundle.tar.gz` **3,448,850 B**（SHA-256 `6f2b28eb43f95297ed2d6c193504c00e0a4232b5d11592052d370cf983cc8e1a`），`.sha256` 齐备；证据 `.tools/final-amd64-verify/`；CI 作业待验证 |
| arm64 唯一一次构建与 CTest | Ubuntu 16.04 容器（本机 QEMU 模拟，不等于真机），发行版 Qt 5.5.1 / GCC 5.4 / CMake 3.5.1 | **最终构建 CTest 12/12 通过（137.65 s，QEMU，非真机）**；`kylinmemo_1.3.1_arm64.deb` **2,536,564 B**（SHA-256 `0f39d659b2381d6d240d58f86809d68ccff118a1c735dc390a2c95c883d0dbcd`），`kylinmemo_1.3.1_arm64_user-bundle.tar.gz` **3,391,870 B**（SHA-256 `ec70398e156731902884a9b7bbe1335136ae855b3ee19c95922ed082b6212f72`），`.sha256` 齐备；AArch64 最高依赖 GLIBC 2.17 / GLIBCXX 3.4.14（`libc6 (>= 2.17)`）；证据 `.tools/arm64-verify/out/build-20261228T124350Z/`；CI 作业待验证 |
| 旧 Xenial Qt 5.5 品牌 SVG 图标退出崩溃（焦点兼容验证） | Ubuntu 16.04 容器，发行版 Qt 5.5.1 / xcb / fcitx；amd64 + ARM64 | **已定位并修复**：品牌定制的 SVG 由 `QIcon` 静态缓存持有，程序退出、Qt 卸载插件后再析构 `QIcon` 会调用已卸载插件代码，导致 **rc139**（调试器 + SVG/无品牌 A/B 在 amd64 定位，ARM64 同现）。最终在 `src/app/Branding.cpp` 用 `qAddPostRoutine(clearIconCacheAtApplicationExit)` 在应用退出、插件卸载前释放静态 `QIcon` 缓存；用 Qt 5.5.1 构建后，同样的品牌 xcb + fcitx 冒烟**退出码 0**，**`branding` CTest 通过**。区分：无头 SVG 图片插件（`imageformats/libqsvg.so`，仅光栅解码）与图形 SVG 图标引擎（`iconengines/libqsvgicon.so`，`QIcon` 指向 SVG 时使用）——该崩溃只在后者叠加静态缓存越界析构时出现 |
| 系统 Qt 小包安装与启动 | Ubuntu 16.04 准备镜像（基础图形库 + Qt 5.5.1 运行库，无开发包），断网，Xvfb `--smoke-test` | **amd64 与 ARM64（QEMU）最终包均 `test-runtime --verify` 离线 rc=0**：解包安装、ELF/版本/架构/Depends 检查与品牌、xcb/SQLite/SVG/fcitx 插件加载冒烟通过，品牌 postinst/prerm 与卸载清理通过；麒麟真机待验 |
| 用户级包非 root 安装、升级、卸载 | Ubuntu 16.04 准备镜像，`--user 1000:1000`，断网 | **amd64 最终包：Xenial 与 Focal 上完整规范套件均通过**（合成离线安装/升级/回滚/属主/数据保留测试，及系统 Qt GUI、应用启动、重装与卸载；`.tools/final-amd64-verify/logs/user-installer-*.log`）。**ARM64 QEMU：完整规范套件 rc=1（`/proc` 守卫的 QEMU 限制，见上）；real-archive-only 子集 Xenial/Focal 均 rc=0**。原生 ARM/麒麟真机待验 |
| 运行时第二次冒烟（deb 与用户级包） | Ubuntu 20.04 准备镜像，断网，Xvfb `--smoke-test` | **amd64 与 ARM64（QEMU）最终包均 `test-runtime --verify` 离线 rc=0**（品牌、插件加载、postinst/prerm 与卸载清理通过）；amd64 用户级包完整规范套件在 Focal 同样通过；麒麟真机待验 |
| 更名前直接 amd64 二进制冒烟（未走最终 deb / 用户级包） | Ubuntu 16.04（Qt 5.5.1）与 Ubuntu 20.04（Qt 5.12.8）运行时容器，**不是**麒麟实机、麒麟虚拟机或厂商 Qt 运行库（协调员转述） | 两种 Ubuntu 容器运行时里冒烟均通过；麒麟厂商运行库仍待真机验证（更名后最终包：amd64 与 ARM64 QEMU 的 `test-runtime` 离线冒烟均已 rc=0） |
| GitHub Actions 完整运行（三个构建目标 + `update-bundle`） | 已有早期失败/取消记录（运行 52332018089、52332848241）；尚无最终成功运行 | **尚无最终 Actions 成功，不作 CI 通过声明**。早期两次 Linux Qt 5.5.1 编译不匹配已修复：第一次（52332018089）`src/app/LegacyImport.cpp` 对非 const `QDir::rename` 的 const `QDir` 调用报错（Linux arm64/amd64 编译失败，Windows 被后续 push 取消）；第二次（52332848241）`tests/tst_branding.cpp:822` 在 Qt 5.5 下调用 `QImage::pixelColor` 报错（Linux arm64/amd64 编译失败）；后续最终结果未取得 |
| 麒麟 V10 SP1 虚拟机 / 旧版麒麟实机 / 飞腾 ARM64 真机 | 用户实机 | 未进行，由用户试用 |

### 更名前旧路线的历史结果（仅作背景）

| 环境或产物 | 当时的结果 |
|---|---|
| 银河麒麟 V10 SP1 2503 x86_64 虚拟机（更名前 KylinNote，Ubuntu 20.04 构建的 Qt 5.12.8 小包） | 用户已安装并反馈可以正常使用；运行库 Qt `5.12.12+dfsg-0kylin1k1.54`、glibc `2.31`、libstdc++ 提供至 `GLIBCXX_3.4.28`。该结果不冒充当前 KylinMemo 版本的验收 |
| 银河麒麟 x86_64 虚拟机（更名前 KylinList） | 2026-11-10 用户实测当时 Linux 包，反馈窗口表现与 Windows 一致；具体补丁号未另行读取 |
| GitHub Actions 2026-11-10 [运行 #42763725286](https://github.com/hualiyexi/kylinnote/actions/runs/42763725286) | 当时三目标构建、测试、打包与安装启动检查通过；Windows 在首次 UI 测试异常退出后以相同源码重试通过 |
| 本地 Ubuntu 16.04 amd64 容器（2026-12-22，旧路线从源码构建 Qt 5.12.8） | CTest 通过；旧 bundle 在干净 Ubuntu 16.04 断网安装通过 ELF 依赖闭合与 Xvfb 启动冒烟，同一 bundle 在 Ubuntu 20.04 向前兼容测试通过。1.3.1 已不再使用这条源码构建路线 |
| 旧版银河麒麟实机（KylinList 1.0.0 与 2026-12-26 反馈） | 系统Qt 包无法启动；双击 deb 安装失败、`dpkg -i` 成功；浏览器 Chromium 86，内核约 Linux 5.3.x |

旧路线的 bundle 曾用 `-no-opengl` 从源码构建 Qt 并关闭 xcb-xinput，以避免引入旧系统没有的 `libGL` / `libEGL` / `libxcb-xinput0`。新路线直接使用 Xenial 发行版 Qt 包，其实际链接与依赖以打包脚本的 ELF 依赖闭合检查为准，新增系统依赖后仍须在最旧目标麒麟上验证安装与启动。

打包依赖不能照抄构建机包名或版本：`packaging/build-deb.sh` 的 glibc 下限从 ELF 实际引用的 `GLIBC_*` 符号计算，`libgcc` 使用 `libgcc-s1 | libgcc1` 兼容旧包名，`libstdc++6` 声明对应 GCC 5 的 `GLIBCXX_3.4.21`；用户级包不含任何 Qt 库或插件，不会覆盖目标机的系统库。新增系统依赖或修改打包脚本后，必须在最旧目标麒麟上验证安装与启动，不能只用 Ubuntu 20.04 容器或较新麒麟虚拟机的通过结果代替。

目标机没有 `qmake` 不代表没有 Qt：`qmake` 属于开发工具，运行应用只需要 Qt 运行库及插件。

## 本机网页主界面的验证边界（1.3.0 起）

主面板由系统浏览器打开本地 WebUI，Qt 常驻进程仍用 Qt Widgets 绘制便签、小组件和提醒弹窗。便签和桌面小组件使用真正的原生窗口；托盘、提醒和后台任务不依赖浏览器存活。旧原生主面板专用源码仍只留在测试 fixtures 静态库，尚未物理删除；当时进度与剩余工作见历史交接文档 [webui-desktop-handoff.md](webui-desktop-handoff.md)，其中的旧名、旧分支和旧指令不作为当前要求。

- **离线图形安装**：用户级包是无 root 或双击 deb 失败时断网图形安装的交付形式，不要求终端、系统 deb 图形安装器或在线补依赖；它不含 Qt，目标机必须已有系统 Qt 5.5.1 及更新的 Qt 5，这是声明的环境前提，而不是靠安装器当天补齐。图形安装器本身链接系统 Qt，若系统缺少核心 Qt 或 xcb 平台插件，文件管理器可能根本无法启动它，此时不承诺会有定制错误对话框；安装器能启动但应用或 SQLite 等运行前提不完整时，其自检可以给出诊断并拒绝切换，不会现场联网补装。1.3.1 起不为缺少 Qt 的超范围系统重新引入自带 Qt 的包。deb 构建和测试保留；已知旧机双击 deb 图形安装失败，因此 deb 不是图形安装的保证。CI 的 `dpkg -i` 测试不能替代图形安装验证。
- **离线运行**：前端及新增运行依赖随安装包携带，不依赖现场下载、CDN、开发工具或浏览器预缓存。现有 CI 在准备好基础系统库后断网安装，不证明裸系统自带浏览器。复用系统 Chromium 时须明确列为环境前提，缺失或不兼容时明确提示，不能要求现场联网补装。
- **需要现场补验时**：在旧麒麟断网、浏览器无缓存条件下，从托盘打开本机回环地址，确认实际打开的浏览器版本、页面加载、中文录入、保存及便签联动；关闭浏览器后确认提醒仍可用。沿用仓库 Chromium 78 兼容目标，另测现场 Chromium 86。只在安装或启动失败时补记包名、系统版本、架构、glibc 和错误信息，无需预先收集完整机器清单。

## 日常工作方式

1. 在 Windows 开发、预览，保持 C++14 以及 Qt 5.5.1（Linux）与 Qt 5.12.8（Windows）都可用的 API。
2. 推送到 `main`，由 CI 在固定环境构建并运行现有测试：Ubuntu 16.04 完成唯一一次构建，Ubuntu 20.04 做运行时第二次冒烟。命令见[构建文档](building.md)。Xenial Qt 5.5 的离屏 CTest 依赖 CMake 在配置阶段准备的扁平 QPA 字体目录（官方系统包 `fonts-dejavu-core`、`fonts-wqy-microhei` 与 `tzdata`）；它只影响测试环境，不改应用配置、不随包分发字体、不涉及应用 UI 改动，详见构建文档。
3. 从对应运行的 Artifacts 下载 `kylinmemo-linux-arm64`、`kylinmemo-linux-amd64` 或 `kylinmemo-windows-x64`。两个 Linux 架构各自包含系统 Qt 小包和用户级包 `*_user-bundle.tar.gz` 及 `.sha256`。普通推送、PR 和手动运行只生成构建产物；`v*` 标签在三个构建目标全部通过后自动创建 Release。`kylinmemo-update-bundle` 是可直接交给内网发布服务的更新发布目录，部署与发布流程见[内网软件更新](updates.md)。
4. 在麒麟上安装对应架构的产物并使用。首次真机试用时确认启动、任务与清单保存、中文输入、多提醒、托盘和便签表现；开发测试使用独立数据目录。首次前台启动若存在兼容旧库候选，会显示 `导入`、`不导入，开始使用`、`退出，下次决定`（默认/关闭窗口即退出且不建库；自动导入只在用户确认后发生；后台启动遇候选暂缓且不建库；已有内容的目标直接跳过导入）；旧程序运行、被锁或复制校验失败时保留旧数据并可 `重试`，若旧库有未处理回滚日志或残留锁，先用旧程序打开旧库并正常退出后再试；验收时不得仅凭旧数据库存在就当作新数据已导入，并须确认旧程序与旧数据仍保留。

保留普通 CTest、包架构和依赖检查，以及打包后的安装启动测试。这些由脚本自动执行。Windows 的 Qt 插件路径、`qt.conf` 和 `windeployqt --release` 是已经定位并修复的问题，继续保留。

## 何时重新检查兼容性

以下变化才需要重新评估构建基线或做针对性实测：

- 升级 Ubuntu 镜像、Qt、编译器或增加新的运行时依赖。
- 更换目标系统、CPU 架构，或改用 Wayland 等其他桌面路径。
- 新增全局快捷键、自启、通知、窗口层位等平台能力，或出现具体安装、加载、桌面行为问题。

普通任务、日历、搜索和界面逻辑的改进沿用现有基线与测试即可。官方适配工具、厂商认证、环境报告归档和发布验收模板不属于本项目的日常流程；遇到实际需要时再选择工具。

早期的第三方容器调研保存在[研究记录](research/kylin-container-and-clipboard.md)，仅作背景参考。当前构建直接使用 Ubuntu 16.04（唯一一次构建）与 Ubuntu 20.04（运行时冒烟），无需引入第三方麒麟容器。
