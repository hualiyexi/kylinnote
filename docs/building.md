# 构建、测试与离线打包

KylinList 使用 C++14、Qt Widgets、Qt Sql/SQLite 和 Qt Network。Linux 系统 Qt 小包固定在 Ubuntu 20.04 容器中构建，使用发行版的 Qt 5.12.8；旧版银河麒麟（以 Ubuntu 16.04 LTS 为既定系统基线，Python 3.5.x 用户态）使用的 bundle 固定在 Ubuntu 16.04 容器中构建，Qt 5.12.8 从源码编译。Windows 同样使用 Qt 5.12.8，搭配 MinGW 7.3 x64。Markdown 解析器 MD4C 0.5.2 已随源码附带。

## 日常优先使用 CI 产物

普通开发无需自己重复搭建打包环境。推送到 `main` 后打开 [Actions](https://github.com/hualiyexi/kylinnote/actions/workflows/build.yml)，进入对应提交的成功运行，在页面底部的 **Artifacts** 下载：

- `kylinlist-linux-arm64`：飞腾等 ARM64 设备使用，包含系统 Qt 小包、自带 Qt 的 deb 和用户级 `user-bundle`。
- `kylinlist-linux-amd64`：x86_64 麒麟或 x86 虚拟机使用，包含同样三种安装形式。
- `kylinlist-windows-x64`：包含安装 EXE 和便携 ZIP。

旧版银河麒麟优先用自带 Qt 5.12.8 的同架构用户级包，解压后双击包内图形安装器，无需 root。确认机器支持系统 deb 安装、且具备授权时，也可选自带 Qt 的 `kylinlist_<版本>_<架构>_bundle.deb`；较新麒麟可选没有 `_bundle` 后缀的系统 Qt 小包。安装命令为 `sudo apt install ./kylinlist_<版本>_<架构>[_bundle].deb`，架构填 `arm64` 或 `amd64`；基础系统依赖已齐时，也可离线用 `sudo dpkg -i 文件名.deb`。目标机无需 qmake 或开发工具。Artifacts 保留 14 天；`v*` 标签对应的三个构建目标全部通过后，产物会放入 [Releases](https://github.com/hualiyexi/kylinnote/releases)。

具体环境、已验证结果及何时需要重新检查见[兼容性基线](kylin-development-workflow.md)。**部署用客户端安装包只从上述 GitHub CI 获取，不在开发机本地编译。**日常内网发布可直接用 `python -I kylinlist-deploy/fetch_ci_release.py <RUN_ID> <新目录>` 下载并核验完整 `kylinlist-update-bundle`，再用 `bash kylinlist-deploy/package.sh <目录>` 生成自动发布的 incoming；详见[更新流程](updates.md)与 `kylinlist-deploy/README.txt`。以下本地构建命令只用于开发、兼容性诊断或单独测试，不是日常发布步骤。

## WebUI：先构建离线资源

以下步骤用于 1.3.0 起的 WebUI 版本，旧版发布包仍可参考原有路径。构建机使用 Node.js 22.23.4，在仓库根目录、运行下文任一平台的 CMake 或打包命令**之前**执行：

```powershell
npm --prefix web ci --ignore-scripts --no-audit --no-fund
npm --prefix web test
npm --prefix web run build
```

前端改动后重跑测试和最后的构建。CI 在进入 Linux 兼容容器之前生成 `web/dist/`，不在旧 glibc 容器中运行 Node。CMake 把同一份产物复制到构建目录的 `bin/web/`，安装到 Windows 的 `web/` 或 Linux 的 `share/kylinlist/web/`。不要只拷贝可执行文件。目标机需要兼容的系统浏览器，不需要 npm、Node、独立 Web 服务或互联网。原生提醒和便签不依赖浏览器通知权限。

Linux 旧基线构建还调用 `packaging/user-installer/build.sh`，从同架构 bundle 生成 `kylinlist_<版本>_<架构>_user-bundle.tar.gz` 和 SHA-256 校验文件。解压到可执行、保留 Linux 权限的目录，双击“安装麒麟清单”。程序装在 `~/.local/opt/kylinlist/`，不用系统 deb 安装器。旧用户版首次升级时先退出程序，再运行新版安装器；之后新版可以在确认后通过 `userBundles` 在线更新，不会使用 deb 包替换。卸载仅移除受管程序和入口，不删除个人数据。普通用户可在 Linux 运行 `bash packaging/user-installer/test.sh` 做隔离模拟，传入压缩包路径则额外验证真实安装器和 X11 启动。现场文件管理器解压、双击和浏览器版本仍须在麒麟验证。

## Windows 本地工具（全部位于仓库 .tools）

需要已有 Python 3.9+ 和 Windows 10/11 自带的 `curl.exe`。以下 PowerShell 命令以仓库根目录为工作目录；本机实测可用的 Python 是 `C:\Users\<用户>\AppData\Local\Programs\Python\Python311\python.exe`（`python -V` 能找到即可，不必安装到 `C:\Python313`）。无需修改全局 PATH，也无需 Qt 账号或用户密钥。

Qt 官方仓库对 `aqtinstall` 拉取 7z 包会限速到几 KB/s（实测 40 分钟未能完成 qtbase），因此不固定 aqt 版本，改为 **`curl` 直连同一批官方归档**，再用 py7zr 解压合并成 aqt 的标准目录布局。`curl` 自动顺延仓库的 `.mirrorlist` 镜像，实测约 1 MB/s。

```powershell
python -m venv .tools/venv
New-Item -ItemType Directory -Force .tools/tmp,.tools/appdata,.tools/dl,.tools/bin,.tools/Qt | Out-Null
# 仅影响这个 PowerShell 进程；pip 缓存和临时目录都留在仓库内。
$env:TEMP = "$PWD/.tools/tmp"
$env:TMP = $env:TEMP
$env:APPDATA = "$PWD/.tools/appdata"
& ./.tools/venv/Scripts/python.exe -m pip install --disable-pip-version-check --timeout 120 --retries 8 py7zr

# Qt 归档固定到 5.12.8-0-202004051457 这一版，SHA1 与官方 .sha1 一致。
$QtPkg  = 'https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt5_5128/qt.qt5.5128.win64_mingw73/'
$ToolPkg = 'https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/tools_mingw/qt.tools.win64_mingw730/'
# schannel 证书吊销检查在这类内网/受限网络下会报 CRYPT_E_NO_REVOCATION_CHECK，需关闭。
$Curl = @('--fail', '--location', '--retry', '5', '--retry-delay', '2',
          '--connect-timeout', '20', '--silent', '--show-error', '--ssl-no-revoke')
$Archives = @(
    @{ Url = $QtPkg + '5.12.8-0-202004051457qtbase-Windows-Windows_10-Mingw73-Windows-Windows_10-X86_64.7z';
       Sha1 = '68b7ee7a700d7361042c1f59128bda960879b484' },
    @{ Url = $QtPkg + '5.12.8-0-202004051457qtsvg-Windows-Windows_10-Mingw73-Windows-Windows_10-X86_64.7z';
       Sha1 = '8d4dd27dbb658a56e2f598f0a055123dabe4b046' },
    @{ Url = $QtPkg + '5.12.8-0-202004051457qttools-Windows-Windows_10-Mingw73-Windows-Windows_10-X86_64.7z';
       Sha1 = '3c8941b02126ff488049c7cec5f7407ff6a95024' },
    @{ Url = $QtPkg + '5.12.8-0-202004051457x86_64-7.3.0-release-posix-seh-rt_v5-rev0-runtime.7z';
       Sha1 = '84f0d3499cd42cd82773faa34443446969c865b2' },
    @{ Url = $ToolPkg + '7.3.0-1-202004170606x86_64-7.3.0-release-posix-seh-rt_v5-rev0.7z';
       Sha1 = '518f7ab802dc99f4a309105bed1c9bc01e5f7398' }
)
foreach ($a in $Archives) {
    $file = Join-Path $PWD ('.tools/dl/' + (Split-Path -Leaf $a.Url))
    & curl.exe @Curl -o "$file.part" $a.Url
    if ($LASTEXITCODE -ne 0) { throw "下载失败: $($a.Url)" }
    if ((Get-FileHash "$file.part" -Algorithm SHA1).Hash -ne $a.Sha1) { throw "SHA1 不符: $file" }
    Move-Item -Force "$file.part" $file
}

# 解压后合并：qtbase/qtsvg/qttools/MinGW 运行时都落到同一个 5.12.8/mingw73_64。
# 顶层目录名取自归档内的 5.12.8/ 或 Tools/；robocopy 退出码 <8 即成功。
foreach ($z in Get-ChildItem .tools/dl -Filter *.7z) {
    $out = Join-Path $PWD ('.tools/dl/x-' + $z.BaseName)
    & ./.tools/venv/Scripts/python.exe -m py7zr x $z.FullName $out
    if ($LASTEXITCODE -ne 0) { throw "解压失败: $($z.Name)" }
    $from = Join-Path $out '5.12.8/mingw73_64'
    if (Test-Path $from) {
        & robocopy $from .tools/Qt/5.12.8/mingw73_64 /E /NFL /NDL /NJH /NJS /NP | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "合并失败: $($z.Name)" }
    }
    $from = Join-Path $out 'Tools/mingw730_64'
    if (Test-Path $from) {
        & robocopy $from .tools/Qt/Tools/mingw730_64 /E /NFL /NDL /NJH /NJS /NP | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "合并失败: $($z.Name)" }
    }
    Remove-Item $out -Recurse -Force
}

# CMake 与 Ninja 从官方 GitHub Release 取预编译包。
# files.pythonhosted.org 在本机持续读超时，pip 装 cmake/ninja 的方案不可用。
& curl.exe @Curl -o .tools/dl/ninja.zip 'https://github.com/ninja-build/ninja/releases/download/v1.13.0/ninja-win.zip'
if ($LASTEXITCODE -ne 0) { throw '下载 ninja 失败' }
& curl.exe @Curl -o .tools/dl/cmake.zip 'https://github.com/Kitware/CMake/releases/download/v3.31.10/cmake-3.31.10-windows-x86_64.zip'
if ($LASTEXITCODE -ne 0) { throw '下载 cmake 失败' }
Expand-Archive .tools/dl/ninja.zip -DestinationPath .tools/bin -Force
Expand-Archive .tools/dl/cmake.zip -DestinationPath .tools/dl/cmake-unpack -Force
Move-Item (Get-ChildItem .tools/dl/cmake-unpack -Directory | Select-Object -First 1).FullName .tools/cmake
Remove-Item .tools/dl/cmake-unpack -Recurse -Force

# 自检：以下路径必须全部存在。
& ./.tools/Qt/5.12.8/mingw73_64/bin/qmake.exe -v
& ./.tools/Qt/Tools/mingw730_64/bin/g++.exe --version | Select-Object -First 1
& ./.tools/cmake/bin/cmake.exe --version | Select-Object -First 1
& ./.tools/bin/ninja.exe --version
```

本地构建使用的工具路径：

| 工具 | 仓库相对路径 |
| --- | --- |
| Python（仅用于解压） | `.tools/venv/Scripts/python.exe`（`-m py7zr`） |
| CMake / CTest | `.tools/cmake/bin/cmake.exe` / `ctest.exe` |
| Ninja | `.tools/bin/ninja.exe` |
| Qt 5.12.8 | `.tools/Qt/5.12.8/mingw73_64` |
| MinGW 7.3 | `.tools/Qt/Tools/mingw730_64` |
| windeployqt | `.tools/Qt/5.12.8/mingw73_64/bin/windeployqt.exe` |

下载好的归档留在 `.tools/dl`（约 140 MB），重复执行时会重新校验 SHA1；`.tools/` 已在 `.gitignore` 中，不进仓库。

`packaging/build-windows.ps1` 以 **UTF-8 BOM** 保存；PowerShell 5.1 对无 BOM 的 UTF-8 中文注释可能按 ANSI 误解析。脚本内把 `TEMP/TMP` 定向到构建目录（本机默认临时目录不可写），并在 `finally` 恢复 `PATH/TEMP/TMP/QT_PLUGIN_PATH/QT_QPA_PLATFORM_PLUGIN_PATH/QT_QPA_PLATFORM/KYLINLIST_DATA_DIR`，不写入用户级或机器级环境变量。本机 PowerShell 执行策略禁止直接运行未签名脚本时，用下面命令的进程级 `Bypass`（不修改策略设置）。

开发构建、运行 CTest、部署并生成便携 ZIP：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File packaging/build-windows.ps1 `
    -CMake "$PWD/.tools/cmake/bin/cmake.exe" `
    -Ninja "$PWD/.tools/bin/ninja.exe" `
    -QtRoot "$PWD/.tools/Qt/5.12.8/mingw73_64" `
    -CompilerRoot "$PWD/.tools/Qt/Tools/mingw730_64" `
    -SkipInstaller
```

默认编译输出在 `build-windows/bin`，实际部署目录在 `build-windows/package/KylinList-1.1.0-Windows-x64`，ZIP 在 `dist`。脚本先运行 CTest，再对部署后的程序执行 `--smoke-test --data-dir <独立目录>`；冒烟时移除 PATH 中的 Qt/编译器目录，以发现部署遗漏。它保留 Qt 的 SQLite、SVG、Windows 平台插件，并用 `windeployqt --compiler-runtime` 携带 MinGW 运行时。

调试 UI 时运行部署目录中的程序，参数 `--data-dir` 会隔离数据库、设置和单实例通道：

```powershell
& './build-windows/package/KylinList-1.1.0-Windows-x64/kylinlist.exe' `
    --data-dir "$PWD/.tools/dev-data"
```

生成安装 EXE 还需 Unicode Inno Setup 6，可安装在 `.tools/InnoSetup`，然后将其完整路径传入：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File packaging/build-windows.ps1 `
    -CMake "$PWD/.tools/cmake/bin/cmake.exe" `
    -Ninja "$PWD/.tools/bin/ninja.exe" `
    -QtRoot "$PWD/.tools/Qt/5.12.8/mingw73_64" `
    -CompilerRoot "$PWD/.tools/Qt/Tools/mingw730_64" `
    -InnoSetupCompiler "$PWD/.tools/InnoSetup/ISCC.exe"
```

CI 使用 Windows runner 自带的 `C:/Program Files (x86)/Inno Setup 6/ISCC.exe`。安装器面向 Windows 10/11 x64，默认安装至当前用户的 `%LOCALAPPDATA%\Programs\KylinList`，无需管理员权限，支持中文/空格路径；Qt 与插件都随包携带，目标机不必安装 Qt。正式安装版首次运行默认开启登录自启，用户关闭后不会被再次自动打开；便携版、开发构建与隔离测试运行不自动登记真实自启动。卸载只移除应用文件和指向本安装的登录启动项，保留应用数据目录中的 SQLite 与设置。便携 ZIP 也使用当前用户数据目录，可用 `--data-dir` 指定独立目录。

`-BuildDir`、`-OutputDir`、`-CTest`、`-Parallel` 可显式覆盖；所有工具参数都接受完整路径。`-SkipArchive` 适合重复开发构建，`-SkipTests` 仅用于本地诊断；CI 不跳过测试。MSVC 可直接用 CMake 配置并编译，已启用 `/utf-8`；现有部署脚本固定使用 MinGW，不混用 MSVC 与 MinGW Qt。

### 桌面便携预览包

`packaging/publish-desktop.ps1` 在 `build-windows.ps1` 之上做两步：先完整构建并跑 CTest 与部署冒烟，再把 `package/KylinList-<版本>-Windows-x64` 用 `robocopy /MIR` 整体镜像到桌面固定目录 `KylinList-Test`。路径固定，每次改完代码重跑一次即可在桌面同一点启动最新构建：

```powershell
pwsh -File packaging/publish-desktop.ps1
```

默认工具路径与 `build-windows.ps1` 相同，可用 `-TargetDir`、`-SkipTests`、`-SkipBuild` 调整。覆盖前有两道保护：目标目录必须带首次运行写入的 `.kylinlist-portable` 标记，且程序未在运行；镜像后比对源/目标 `kylinlist.exe` 的 SHA256。该包用于 Windows 开发预览，不代表银河麒麟 V10 SP 验收。

## Linux 原生构建

Ubuntu 20.04 的主要开发依赖：

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake binutils file dpkg-dev \
  qtbase5-dev qtbase5-dev-tools qt5-qmake libqt5sql5-sqlite \
  libqt5svg5 libqt5svg5-dev libx11-dev libxext-dev libxrender-dev \
  libxi-dev libgl1-mesa-dev libxcb-xinerama0 libxkbcommon-x11-0
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON -DKYLINLIST_REQUIRE_X11=ON
cmake --build build-linux --parallel
(cd build-linux && ctest --output-on-failure)
```

`kylinlist_core` 包含数据库、任务领域、调度和跨平台 IPC；`kylinlist_ui` 包含 Qt Widgets 装配，可供 `test_ui` 链接；`test_tasks` 链接 core。Qt Network 的 `QLocalServer`/`QLocalSocket` 负责单实例唤醒。Qt DBus 和可选 D-Bus 适配器仅在 UNIX 且 `KYLINLIST_WITH_DBUS=ON` 时编译；Windows 不需要 D-Bus。Linux 安装 `libx11-dev` 可保留 X11 平台扩展能力，用户快捷键策略由应用控制。

## ARM64 / amd64 deb：常规包与离线 bundle

在原生 ARM64 主机运行：

```bash
bash packaging/build-deb.sh --arch arm64
bash packaging/build-deb.sh --arch arm64 --bundle-qt
```

在原生 x86_64 主机使用同一入口：

```bash
bash packaging/build-deb.sh --arch amd64
bash packaging/build-deb.sh --arch amd64 --bundle-qt
```

脚本核对构建环境与包内 ELF 的架构；`--arch` 不能转换 CPU 指令。ARM64 用于目标机，amd64 用于 x86 麒麟虚拟机。系统包和 bundle 使用独立的构建目录，避免缓存混用。打包入口要求 Qt 5.12.8，直接查询系统 qmake 的版本与插件路径。

常规包依赖目标机系统 Qt；bundle 将 Qt 和非基础运行库放在 `/usr/lib/kylinlist`，`/usr/bin/kylinlist` 启动包装脚本设置路径。必须携带 xcb、SQLite、SVG 图片及 SVG 图标插件；旧版兼容 bundle 还携带 fcitx、ibus、compose 输入法插件和 GIF/ICO/JPEG 图片插件。依赖闭合检查读取每个 ELF 的 `DT_NEEDED`，要求它实际存在于 bundle 内，或属于明确的基础系统库列表；构建机恰好装有 Qt 不会让遗漏通过。

旧版麒麟兼容 bundle 必须在 `ubuntu:16.04` 中构建，不能直接使用 Ubuntu 20.04 的 Qt 包：`packaging/ci-build-legacy.sh` 会安装构建工具、时区数据与 `extra-cmake-modules`，下载校验固定 SHA-256 的 qtbase / qtsvg 5.12.8 及 fcitx-qt5 1.2.4 源码，由 `packaging/build-legacy-qt.sh` 在 glibc 2.23 / GCC 5 上编译 Qt 和 fcitx 输入法插件；`-no-opengl` 与 Ubuntu 16.04 缺少 `libxcb-xinput-dev` 使 bundle 不依赖 `libGL` / `libEGL` / `libxcb-xinput0`。系统 Qt 小包仍由 `packaging/ci-build.sh` 在 Ubuntu 20.04 中构建。旧版基线的 SQLite 3.11 不支持表值 pragma 函数，因此测试统一通过 `PRAGMA table_info/foreign_key_list` 语句读取 schema 信息，确保测试本身也能在旧系统基线运行。

本机已有两份可复用的构建镜像：`kylinlist-builder:focal`（amd64）和 `kylinlist-builder:focal-arm64`（arm64）。它们是在 Ubuntu 20.04 上安装编译器、CMake、Qt 等依赖后保存的本地镜像。Windows PowerShell 下可直接构建小包：

```powershell
docker run --rm --platform linux/arm64 `
  --mount "type=bind,source=$PWD,target=/src" --workdir /src `
  kylinlist-builder:focal-arm64 `
  bash packaging/build-deb.sh --arch arm64 --output-dir /src/dist
```

测试 x86 麒麟虚拟机时，将平台改为 `linux/amd64`、镜像改为 `kylinlist-builder:focal`、架构改为 `amd64`。脚本拒绝覆盖同名 deb 或校验文件；重建同版本时可用新的 `--output-dir`。Git Bash 执行带 `/src` 等容器路径的 Docker 命令时，需在 `docker` 前加 `MSYS_NO_PATHCONV=1`，避免路径被转换成 Windows 路径。

没有本地构建镜像时，完整 Linux 构建分两个容器执行：Ubuntu 20.04 产出系统 Qt 小包，Ubuntu 16.04 产出旧版兼容 bundle：

```powershell
docker run --rm --platform linux/arm64 `
  --mount "type=bind,source=$PWD,target=/src" --workdir /src `
  ubuntu:20.04 bash packaging/ci-build.sh
docker run --rm --platform linux/arm64 `
  --mount "type=bind,source=$PWD,target=/src" --workdir /src `
  ubuntu:16.04 bash packaging/ci-build-legacy.sh
```

ARM64 容器在 Windows x64 上通过 Docker 的模拟能力运行，CI 则为 ARM64 与 amd64 分别使用对应架构的原生 runner。上面的命令也可将平台改为 `linux/amd64`；两个脚本根据容器内的原生架构选择打包参数。`build-deb.sh` 从 ELF 实际 `GLIBC_*` 符号计算 `libc6` 下限，`libgcc` 使用 `libgcc-s1 | libgcc1` 备选依赖；系统小包与 bundle 的构建基线分别为 glibc 2.31 与 2.23（legacy bundle 实测 `libc6 (>= 2.17)`，并要求目标机 `libstdc++6` 至少为 GCC 5.1 / `GLIBCXX_3.4.21`）。具体实测状态见[兼容性基线](kylin-development-workflow.md)。

## bundle 的自动安装启动测试

此流程已由 CI 执行；日常开发直接下载产物即可。修改 bundle 打包逻辑后，需要本地复现时可用以下命令。测试在独立、没有系统 Qt 的 Ubuntu 16.04 容器中进行（模拟旧版麒麟的用户态），避免构建环境掩盖漏包；准备基础依赖后，断网安装并启动应用。CI 还会在 Ubuntu 20.04 容器中验证同一 bundle 对较新系统的向前兼容。

```bash
bundle=dist/kylinlist_1.3.0_arm64_bundle.deb
docker run --name kylinlist-legacy-runtime-base --platform linux/arm64 \
  -v "$PWD":/src:ro -w /src ubuntu:16.04 \
  bash packaging/test-bundle.sh --prepare "$bundle"
docker commit kylinlist-legacy-runtime-base kylinlist-legacy-runtime:test
docker rm kylinlist-legacy-runtime-base
docker run --rm --platform linux/arm64 --network none \
  -v "$PWD":/src:ro -w /src kylinlist-legacy-runtime:test \
  bash packaging/test-bundle.sh "$bundle"
```

准备阶段安装基础图形依赖、`tzdata` 时区数据（Qt `QTimeZone` 与默认 `Asia/Shanghai` 依赖它）以及验证工具；运行阶段断网执行 `dpkg -i`，检查包内动态库解析。随后通过 Xvfb 启动应用，要求 `--smoke-test` 正常退出、SQLite 数据库已创建，且实际加载了 xcb 和 SQLite 插件。

## CI 与发布

GitHub Actions 的 Linux ARM64、Linux amd64 与 Windows x64 三个构建目标并行执行，均运行 CTest。Linux 两个架构各自使用原生 runner：Ubuntu 20.04 容器构建系统 Qt 小包，Ubuntu 16.04 容器从源码构建 Qt 5.12.8 并产出旧版兼容 bundle；随后分别验证系统小包安装、Ubuntu 16.04 无系统 Qt 环境中的 bundle 断网安装与 X11 启动，以及 Ubuntu 20.04 中的 bundle 向前兼容。对应 Artifacts 为 `kylinlist-linux-arm64` 和 `kylinlist-linux-amd64`。Windows 产出便携 ZIP 和当前用户安装 EXE，上传到 `kylinlist-windows-x64`。

默认令牌仅有 `contents: read`。只有已有 `v*` 标签触发、且两个 Linux 架构和 Windows 的打包 job 都成功后，独立 release job 才获得 `contents: write` 并上传该次产物；普通分支上的 push、PR、手工运行不会创建 Release，也不会自动创建标签。

Qt 的 LGPLv3 文本、MD4C MIT 许可证、Twemoji CC-BY-4.0 全文与署名及第三方说明会随包保留。Qt 对应版本源代码可从 https://code.qt.io/ 获取；fcitx-qt5 平台输入法插件的版本、许可证与源地址，以及彩色 Emoji 的固定版本和校验信息见仓库根的 `THIRD_PARTY.md`。

三个构建目标全部通过后，`update-bundle` 作业运行 `packaging/generate-update-manifest.py`，把原六个安装包和两个用户级包汇总为内网更新发布目录并上传为 `kylinlist-update-bundle`；`v*` 标签构建还会校验标签与 `CMakeLists.txt` 项目版本严格一致。本地只验证单架构时，可对已有产物单独运行生成器：

```bash
python -I packaging/generate-update-manifest.py --dist dist --version 1.2.0 \
  --output dist/update-release --allow-partial linux
```

包版本、安装身份与更新清单的约定见[内网软件更新](updates.md)；发布目录如何部署到内网服务器见 [server/README.md](../server/README.md)。
