# 银河麒麟开发与兼容性基线

更新日期：2026-12-22。KylinList（麒麟清单）是个人自用应用，日常开发沿用已经跑通的构建环境。

**日常兼容性策略：较新麒麟使用 Ubuntu 20.04 中发行版 Qt 5.12.8 构建的系统 Qt 小包；旧版麒麟（Python 3.5.x 用户态，约 Ubuntu 16.04 / glibc 2.23 基线）使用在 Ubuntu 16.04 中从源码构建 Qt 5.12.8 的自带 Qt bundle。** 按目标 CPU 架构原生编译；构建、CTest 和安装启动检查由现有脚本与 CI 完成。

## 固定基线

| 项目 | 当前选择 |
|---|---|
| 主要使用目标 | 银河麒麟桌面操作系统 V10 系列（含 Python 3.5.x 用户态的早期 V10），飞腾 FT-2000，ARM64 |
| 较新系统 Linux 构建环境 | `ubuntu:20.04` 容器，glibc 2.31，发行版 GCC 9 / Qt 5.12.8 |
| 旧版麒麟 bundle 构建环境 | `ubuntu:16.04` 容器，glibc 2.23，GCC 5；Qt 5.12.8 由 `packaging/build-legacy-qt.sh` 从源码构建 |
| Qt 构建版本 | Linux、Windows 均使用 Qt 5.12.8 |
| 源码基线 | C++14、Qt Widgets；新增 API 须能在 Qt 5.12.8 下编译 |
| Linux 桌面路径 | X11，沿用现有托盘、输入法和窗口集成 |
| Windows 用途 | Windows x64 上的开发预览、辅助调试；MinGW 7.3 |
| 较新系统 Linux 安装包 | 使用系统 Qt 的 `kylinlist_<版本>_arm64.deb`，要求目标机已有兼容的 Qt 运行库与插件 |
| 旧版麒麟 Linux 安装包 | 自带 Qt 的 `kylinlist_<版本>_arm64_bundle.deb`，由 Ubuntu 16.04 基线构建 |

Ubuntu 20.04 提供了与较新麒麟环境相符的基础库，适合系统 Qt 小包；旧版麒麟的用户态更旧，系统 Qt 版本也过旧，不能依赖系统 Qt。旧版麒麟应使用 bundle；bundle 在 Ubuntu 16.04 中构建，Qt 配置为 `-no-opengl`（应用只用光栅 QWidget 绘制），并在没有 `libxcb-xinput-dev` 的基线上自动关闭 xcb-xinput，因此不会引入 `libGL`、`libEGL`、`libxcb-xinput0` 等旧系统没有的依赖；同时编译并携带 fcitx 输入法平台插件，适配旧版系统常用的 fcitx 输入框架。旧系统桌面的时区数据由系统 `tzdata` 提供，`QTimeZone("Asia/Shanghai")` 需要该基础包存在，bundle 的 `Depends` 已声明。Windows 开发机通过 Docker 的 Linux 环境完成 deb 构建，无需在麒麟虚拟机里开发。

ARM64 和 x86_64 共用源码，分别编译。`--arch` 用于核对构建架构，不能把 x86 程序转换成 ARM 程序。Windows 本地 Docker 可借助模拟运行 ARM64 容器；GitHub CI 为 ARM64 和 amd64 分别使用对应的原生 runner，在 Ubuntu 20.04 中构建系统 Qt 小包、在 Ubuntu 16.04 中构建旧版兼容 bundle，并分别在独立无系统 Qt 的容器中验证。沿用编译器的默认架构选项，不添加 `-march=native` 或针对更新 ARM CPU 的指令集要求。

## 已经验证的结论

| 环境或产物 | 已有结果 |
|---|---|
| 银河麒麟 V10 SP1 2503 x86_64 虚拟机（更名前 KylinNote） | 用户已安装 Ubuntu 20.04 构建的系统 Qt 小包，并反馈可以正常使用；该结果不冒充当前 KylinList 新库版本的验收 |
| 银河麒麟 x86_64 虚拟机（当前 KylinList） | 2026-11-10 用户实测当前 Linux 包，反馈窗口表现与 Windows 一致；这是当前版本的实际桌面验证，具体补丁号未另行读取 |
| 上述虚拟机的运行库 | Qt `5.12.12+dfsg-0kylin1k1.54`；glibc `2.31`；libstdc++ 提供至 `GLIBCXX_3.4.28` |
| 本地 Ubuntu 20.04 ARM64 容器构建 | 已产出 `Architecture: arm64`、ELF `AArch64` 的 deb |
| GitHub Actions | 2026-11-10 的运行 [#42763725286](https://github.com/hualiyexi/kylinnote/actions/runs/42763725286) 已通过 Linux ARM64、Linux amd64 与 Windows x64 的构建、测试、打包及现有安装启动检查；Windows 在首次 UI 测试异常退出后，以相同源码重试通过 |
| 本地 Ubuntu 16.04 amd64 容器（2026-12-22） | 从源码构建 Qt 5.12.8 与 fcitx 插件，CTest 通过；bundle 在干净 Ubuntu 16.04（glibc 2.23）无系统 Qt、断网安装，通过 ELF 依赖闭合与 Xvfb 启动冒烟；同一 bundle 在 Ubuntu 20.04 向前兼容测试通过 |
| 旧版银河麒麟实机（KylinList 1.0.0） | 用户试装反馈系统 Qt 包无法启动；用户补充该机自带 Python 3.5.x（早期 V10 / Ubuntu 16.04 一档用户态）。旧版应使用 Ubuntu 16.04 基线构建的 bundle；具体补丁号与运行库版本尚未读取 |
| 飞腾 FT-2000 真机 | 尚未试装，由用户实际使用时确认；具体补丁号和运行库版本尚未从真机读取 |

上述结果支撑双基线构建方案：Ubuntu 20.04 产物用于较新系统，Ubuntu 16.04 产物用于旧版麒麟。x86 虚拟机测试和 ARM64 自动化通过各有意义；旧版麒麟与飞腾真机的安装与桌面表现仍以实际试用为准。

目标机没有 `qmake` 不代表没有 Qt：`qmake` 属于开发工具，运行应用只需要 Qt 运行库及插件。较新麒麟可使用几百 KB 的系统 Qt 小包；旧版麒麟或缺少 Qt/插件且不便补齐时，使用自带 Qt 的 bundle。bundle 随包携带 Qt 5.12.8，仍使用系统的 glibc、时区数据、图形驱动和基础桌面库。

打包依赖不能照抄构建机包名或版本：`packaging/build-deb.sh` 的 glibc 下限从 ELF 实际引用的 `GLIBC_*` 符号计算，`libgcc` 使用 `libgcc-s1 | libgcc1` 兼容旧包名，`libstdc++6` 声明 `(>= 5.1)` 对应 GCC 5 的 `GLIBCXX_3.4.21`；bundle 只收集 ELF 直接需要的非基础库，不把系统库的传递依赖复制进来覆盖目标机版本。旧版 bundle 的 Qt 用 `-no-opengl` 构建并关闭 xcb-xinput，避免引入旧系统没有的 `libGL` / `libEGL` / `libxcb-xinput0`。新增系统依赖或修改打包脚本后，必须在最旧目标麒麟上验证安装与启动，不能只用 Ubuntu 20.04 容器或较新麒麟虚拟机的通过结果代替。

## 日常工作方式

1. 在 Windows 开发、预览，保持 C++14 / Qt 5.12.8 可用的 API。
2. 推送到 `main`，由 CI 在固定环境构建并运行现有测试；系统 Qt 小包复用 Ubuntu 20.04，旧版兼容 bundle 复用 Ubuntu 16.04 并缓存源码构建的 Qt 5.12.8。命令见[构建文档](building.md)。
3. 从对应运行的 Artifacts 下载 `kylinlist-linux-arm64`、`kylinlist-linux-amd64` 或 `kylinlist-windows-x64`。两个 Linux 架构各自包含普通包与 bundle。普通推送、PR 和手动运行只生成构建产物；`v*` 标签在三个构建目标全部通过后自动创建 Release。`kylinlist-update-bundle` 是可直接交给内网发布服务的更新发布目录，部署与发布流程见[内网软件更新](updates.md)。
4. 在麒麟上安装对应架构的 deb 并使用。首次真机试用时确认启动、任务与清单保存、中文输入、多提醒、托盘和便签表现；开发测试使用独立数据目录。新包不迁移旧数据，验收时不得把旧数据库是否存在当作新数据已导入。

保留普通 CTest、包架构和依赖检查，以及打包后的安装启动测试。这些由脚本自动执行。Windows 的 Qt 插件路径、`qt.conf` 和 `windeployqt --release` 是已经定位并修复的问题，继续保留。

## 何时重新检查兼容性

以下变化才需要重新评估构建基线或做针对性实测：

- 升级 Ubuntu 镜像、Qt、编译器或增加新的运行时依赖。
- 更换目标系统、CPU 架构，或改用 Wayland 等其他桌面路径。
- 新增全局快捷键、自启、通知、窗口层位等平台能力，或出现具体安装、加载、桌面行为问题。

普通任务、日历、搜索和界面逻辑的改进沿用现有基线与测试即可。官方适配工具、厂商认证、环境报告归档和发布验收模板不属于本项目的日常流程；遇到实际需要时再选择工具。

早期的第三方容器调研保存在[研究记录](research/kylin-container-and-clipboard.md)，仅作背景参考。当前构建直接使用 Ubuntu 20.04（系统 Qt 小包）与 Ubuntu 16.04（旧版兼容 bundle），无需引入第三方麒麟容器。
