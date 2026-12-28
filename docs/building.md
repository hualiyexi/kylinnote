# 构建、测试与离线打包

KylinMemo 使用 C++14、Qt Widgets、Qt Sql/SQLite 和 Qt Network。Linux 的 arm64、amd64 各自只在 Ubuntu 16.04 LTS（Xenial）容器中**构建一次**（目标旧版麒麟即以 **Ubuntu 16.04 LTS** 为既定系统基线，预置 Python 3.5.x，glibc 2.23 档位），直接链接发行版 Qt 5.5.1（GCC 5、glibc 2.23），不再从源码编译 Qt，也不再在 Ubuntu 20.04 中另建一份系统 Qt 小包。同一份 deb 派生出不含 Qt 的用户级安装包。Ubuntu 20.04（Focal）容器只做运行时第二次冒烟。Windows 使用 Qt 5.12.8 搭配 MinGW 7.3 x64。Markdown 解析器 MD4C 0.5.2 已随源码附带。

## 日常优先使用 CI 产物

普通开发无需自己重复搭建打包环境。推送到 `main` 后打开 [Actions](https://github.com/hualiyexi/kylinnote/actions/workflows/build.yml)，进入对应提交的成功运行，在页面底部的 **Artifacts** 下载：

- `kylinmemo-linux-arm64`：飞腾等 ARM64 设备使用，包含 `kylinmemo_<版本>_arm64.deb`、`.deb.sha256`、用户级包 `kylinmemo_<版本>_arm64_user-bundle.tar.gz` 及 `.sha256`。
- `kylinmemo-linux-amd64`：x86_64 麒麟或 x86 虚拟机使用，包含同样四种文件。
- `kylinmemo-windows-x64`：包含安装 EXE、便携 ZIP 和 `windows-update-artifacts.json`。

两种 Linux 形式都是同一份链接系统 Qt 的程序，**目标机必须已有 Qt 5.5.1 及更新的 Qt 5 运行库（Core、Gui、Widgets、Sql、Network、DBus、SVG、SQLite 驱动）与 xcb 平台插件**；1.3.1 起不再提供自带 Qt 的 `_bundle.deb`。有 root 且系统包管理器可用时选 deb：`sudo apt install ./kylinmemo_<版本>_<架构>.deb`，架构填 `arm64` 或 `amd64`；基础依赖已齐时也可离线 `sudo dpkg -i 文件名.deb`。没有 root，或旧麒麟上双击 deb 图形安装失败时，选用户级包：解压到保留 Linux 权限的可执行目录，双击“安装麒麟备忘录”，装到 `~/.local/opt/kylinmemo/`。目标机无需 qmake 或开发工具。Artifacts 保留 14 天；`v*` 标签对应的三个构建目标全部通过后，产物会放入 [Releases](https://github.com/hualiyexi/kylinnote/releases)。

具体环境、已验证结果及何时需要重新检查见[兼容性基线](kylin-development-workflow.md)。**部署用客户端安装包只从上述 GitHub CI 获取，不在开发机本地编译。**日常内网发布可直接用 `python -I kylinmemo-deploy/fetch_ci_release.py <RUN_ID> <新目录>` 下载并核验完整 `kylinmemo-update-bundle`，再用 `bash kylinmemo-deploy/package.sh <目录>` 生成自动发布的 incoming；详见[更新流程](updates.md)与 `kylinmemo-deploy/README.txt`。以下本地构建命令只用于开发、兼容性诊断或单独测试，不是日常发布步骤。

## WebUI：先构建离线资源

构建机使用 Node.js 22.23.4，在仓库根目录、运行下文任一平台的 CMake 或打包命令**之前**执行：

```powershell
npm --prefix web ci --ignore-scripts --no-audit --no-fund
npm --prefix web test
npm --prefix web run build
```

前端改动后重跑测试和最后的构建。CI 在进入 Linux 容器之前生成 `web/dist/`，不在 Xenial 容器中运行 Node。CMake 把同一份产物复制到构建目录的 `bin/web/`，安装到 Windows 的 `web/` 或 Linux 的 `share/kylinmemo/web/`。不要只拷贝可执行文件。目标机需要兼容的系统浏览器，不需要 npm、Node、独立 Web 服务或互联网。原生提醒和便签不依赖浏览器通知权限。

Linux 构建随后调用 `packaging/user-installer/build.sh`，从同架构的系统 Qt deb 生成 `kylinmemo_<版本>_<架构>_user-bundle.tar.gz` 和 SHA-256 校验文件。解压到可执行、保留 Linux 权限的目录，双击“安装麒麟备忘录”。程序装在 `~/.local/opt/kylinmemo/`，不用系统 deb 安装器，也不含任何 Qt 库或插件。旧用户版首次升级时先退出程序，再运行新版安装器；之后新版可以在确认后通过 `userBundles` 在线更新，不会使用 deb 包替换。卸载仅移除受管程序和入口，不删除个人数据。普通用户可在 Linux 运行 `bash packaging/user-installer/test.sh` 做隔离模拟，传入压缩包路径则额外验证真实安装器和 X11 启动。现场文件管理器解压、双击和浏览器版本仍须在麒麟验证。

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

`packaging/build-windows.ps1` 以 **UTF-8 BOM** 保存；PowerShell 5.1 对无 BOM 的 UTF-8 中文注释可能按 ANSI 误解析。脚本内把 `TEMP/TMP` 定向到构建目录（本机默认临时目录不可写），并在 `finally` 恢复 `PATH/TEMP/TMP/QT_PLUGIN_PATH/QT_QPA_PLATFORM_PLUGIN_PATH/QT_QPA_PLATFORM/KYLINMEMO_DATA_DIR`，不写入用户级或机器级环境变量。本机 PowerShell 执行策略禁止直接运行未签名脚本时，用下面命令的进程级 `Bypass`（不修改策略设置）。

开发构建、运行 CTest、部署并生成便携 ZIP：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File packaging/build-windows.ps1 `
    -CMake "$PWD/.tools/cmake/bin/cmake.exe" `
    -Ninja "$PWD/.tools/bin/ninja.exe" `
    -QtRoot "$PWD/.tools/Qt/5.12.8/mingw73_64" `
    -CompilerRoot "$PWD/.tools/Qt/Tools/mingw730_64" `
    -SkipInstaller
```

默认编译输出在 `build-windows/bin`，实际部署目录在 `build-windows/package/KylinMemo-<版本>-Windows-x64`，ZIP 在 `dist`。脚本先运行 CTest，再对部署后的程序执行 `--smoke-test --data-dir <独立目录>`；冒烟时移除 PATH 中的 Qt/编译器目录，以发现部署遗漏。它保留 Qt 的 SQLite、SVG、Windows 平台插件，并用 `windeployqt --compiler-runtime` 携带 MinGW 运行时。

调试 UI 时运行部署目录中的程序，参数 `--data-dir` 会隔离数据库、设置和单实例通道：

```powershell
& './build-windows/package/KylinMemo-1.3.1-Windows-x64/kylinmemo.exe' `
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

CI 使用 Windows runner 自带的 `C:/Program Files (x86)/Inno Setup 6/ISCC.exe`。安装器面向 Windows 10/11 x64，默认安装至当前用户的 `%LOCALAPPDATA%\Programs\KylinMemo`，无需管理员权限，支持中文/空格路径；Qt 与插件都随包携带，目标机不必安装 Qt。正式安装版首次运行默认开启登录自启，用户关闭后不会被再次自动打开；便携版、开发构建与隔离测试运行不自动登记真实自启动。卸载只移除应用文件和指向本安装的登录启动项，保留应用数据目录中的 SQLite 与设置。便携 ZIP 也使用当前用户数据目录，可用 `--data-dir` 指定独立目录。

`-BuildDir`、`-OutputDir`、`-CTest`、`-Parallel`、`-Version` 可显式覆盖（CI 传入与 CMake 项目版本一致的 `-Version`）；所有工具参数都接受完整路径。`-SkipArchive` 适合重复开发构建，`-SkipTests` 仅用于本地诊断；CI 不跳过测试。MSVC 可直接用 CMake 配置并编译，已启用 `/utf-8`；现有部署脚本固定使用 MinGW，不混用 MSVC 与 MinGW Qt。

### 桌面便携预览包

`packaging/publish-desktop.ps1` 在 `build-windows.ps1` 之上做两步：先完整构建并跑 CTest 与部署冒烟，再把 `package/KylinMemo-<版本>-Windows-x64` 用 `robocopy /MIR` 整体镜像到桌面固定目录 `KylinMemo-Test`。路径固定，每次改完代码重跑一次即可在桌面同一点启动最新构建：

```powershell
pwsh -File packaging/publish-desktop.ps1
```

默认工具路径与 `build-windows.ps1` 相同，可用 `-TargetDir`、`-SkipTests`、`-SkipBuild` 调整。覆盖前有两道保护：目标目录必须带首次运行写入的 `.kylinmemo-portable` 标记，且程序未在运行；镜像后比对源/目标 `kylinmemo.exe` 的 SHA256。该包用于 Windows 开发预览，不代表银河麒麟 V10 SP 验收。

## Linux 唯一一次构建：Ubuntu 16.04 LTS + 发行版 Qt 5.5.1

`packaging/ci-build.sh` 是 Linux 唯一的构建入口，必须在 `ubuntu:16.04`（16.04 LTS / Xenial）容器中原生运行（arm64 或 amd64）。脚本会核对 `/etc/os-release` 为 Ubuntu 16.04、glibc 为 2.23，安装编译工具与发行版 Qt 开发包，并断言 `qmake -query QT_VERSION` 输出 **5.5.1**；在更新的系统上运行会直接拒绝，避免悄悄抬高 C++/Qt/glibc 的运行要求。它不会再从源码构建 Qt。首个实际构建环境已确认安装的是 GCC 5.4.0 与发行版 Qt `5.5.1+dfsg-16ubuntu7.7`（amd64）。

项目 `cmake_minimum_required` 已降为 3.5，脚本直接使用 apt 安装的发行版 CMake（Xenial 3.5.1），打印 `cmake --version` 后交给 `build-deb.sh`；**没有任何下载或引导其他 CMake 版本的步骤**。随后依次执行：

```bash
bash packaging/build-deb.sh --arch <arm64|amd64> --version <CMake 项目版本> \
    --build-dir "$PWD/build-deb-<架构>-system" --output-dir "$PWD/dist"
bash packaging/user-installer/build.sh "$PWD/dist/kylinmemo_<版本>_<架构>.deb" "$PWD/dist"
```

CI 通过环境变量把期望版本传入容器，脚本要求它等于 `CMakeLists.txt` 的项目版本，CI 产物不接受版本实验；传入 `HOST_UID`/`HOST_GID` 时会把产物与构建缓存交还给宿主用户。两个架构共用源码，分别编译。

在 Windows 开发机上复现（Git Bash，与 CI 的调用一致；容器路径前加 `MSYS_NO_PATHCONV=1` 避免 `/src` 被转成 Windows 路径）：

```bash
MSYS_NO_PATHCONV=1 docker run --rm --platform linux/arm64 \
  -e KYLINMEMO_EXPECT_VERSION=1.3.1 -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
  -v "$PWD":/src -w /src ubuntu:16.04 bash packaging/ci-build.sh
MSYS_NO_PATHCONV=1 docker run --rm --platform linux/amd64 \
  -e KYLINMEMO_EXPECT_VERSION=1.3.1 -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
  -v "$PWD":/src -w /src ubuntu:16.04 bash packaging/ci-build.sh
```

`KYLINMEMO_EXPECT_VERSION` 可省略；传入时脚本会拒绝与项目版本不一致的构建。产物写到 `dist/`：`kylinmemo_1.3.1_<架构>.deb`、`.deb.sha256`、`kylinmemo_1.3.1_<架构>_user-bundle.tar.gz` 及 `.sha256`。

ARM64 容器在 Windows x64 上通过 Docker 的模拟能力运行，产物是真正的 `arm64` deb，但模拟构建不等于真机验收；GitHub CI 为 ARM64 与 amd64 分别使用对应架构的原生 runner。本机过去保存的 `kylinlist-builder:focal` / `kylinlist-builder:focal-arm64` 镜像属于更名前的 Ubuntu 20.04 路线，**不能再用于构建**；需要本地缓存时，在 `ubuntu:16.04` 中跑过一次后自行 `docker commit` 保存即可。

### `build-deb.sh` 做了什么

- 用法：`bash packaging/build-deb.sh --arch arm64|amd64 --version X.Y.Z [--qmake FILE] [--build-dir DIR] [--output-dir DIR] [--prefix /usr] [--jobs N] [--no-strip] [--shlibdeps]`。`--arch` 只核对原生主机与包内 ELF 的架构，不是交叉编译开关。
- 构建步骤与 CMake 3.5 兼容，不用 `-S/-B`：先在构建目录内配置 `cd <构建目录> && cmake <仓库根> -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_TESTING=ON -DKYLINMEMO_WITH_DBUS=ON -DKYLINMEMO_REQUIRE_X11=ON -DCMAKE_PREFIX_PATH=<Qt 前缀>`，再 `cmake --build <构建目录> -- -j<N>`（`N` 取 `CMAKE_BUILD_PARALLEL_LEVEL`、`--jobs` 或 `nproc`），然后 `ctest -C Release --output-on-failure`，最后 `DESTDIR=<暂存目录> cmake --build <构建目录> --target install` 安装到暂存目录，生成 xz 压缩的 `kylinmemo_<版本>_<架构>.deb` 与 `.deb.sha256`；拒绝覆盖同名文件，重建同版本请换 `--output-dir`。
- 包内只有 `/usr/bin/kylinmemo`、`/usr/lib/kylinmemo/kylinmemo-updater` 与 `/usr/share/kylinmemo/`（网页资源、`install-info.json` 等）；脚本检查包里**不得**出现任何 `libQt5*.so*` 或 Qt 插件。
- `Depends` 从产物实际引用计算：`libc6` 下限取自 ELF 的 `GLIBC_*` 符号，`libstdc++6 (>= 5.1)` 对应 GCC 5 的 `GLIBCXX_3.4.21`（更高会直接失败），`libgcc-s1 | libgcc1` 兼容旧包名，另有 `libx11-6`、`tzdata`，以及 `libqt5core5a` / `libqt5gui5` / `libqt5widgets5` / `libqt5sql5` / `libqt5network5` / `libqt5dbus5` / `libqt5sql5-sqlite` / `libqt5svg5`，全部 `>= 5.5.1`。按版本号这覆盖了旧机的 Qt 5.6.1 与 SP1 的 Qt 5.12.12，但这是设计目标：实际跑过的只有 Ubuntu 容器运行时，麒麟厂商运行库未实测。
- 旧版基线的 SQLite 3.11 不支持表值 pragma 函数，因此测试统一通过 `PRAGMA table_info/foreign_key_list` 语句读取 schema 信息，确保测试本身也能在旧系统基线运行。

### 用户级包：同一份 deb，不含 Qt

`packaging/user-installer/build.sh <系统 Qt deb> <输出目录>` 用 `dpkg-deb -x` 解开刚生成的普通 deb，核对 `install-info.json` 为同一版本/架构的 `system-qt` 身份，把程序、更新助手和 `share/` 重新打包为 `kylinmemo_<版本>_<架构>_user-bundle.tar.gz`（附 `.sha256`）。它写入用户级身份 `user-bundle`，放入 `bin/kylinmemo` 启动脚本，不带任何 `qt.conf`，因此 Qt 完全按系统默认路径找插件；再用发行版 Qt 5.5.1 编译图形安装器“安装麒麟备忘录”。脚本要求 deb 与安装器都必须从**系统路径**解析 `libQt5Core/Gui/Widgets` 等，并再次断言整个包里没有任何 Qt 库或插件。只有这个构建脚本使用 `dpkg-deb`；用户级安装、升级和卸载本身不经过维护者脚本或系统包管理器。

### Linux 本地 CMake 构建（开发用）

Ubuntu 16.04 的开发依赖（与 `ci-build.sh` 一致）：

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential binutils file dpkg-dev cmake qtbase5-dev qtbase5-dev-tools qt5-qmake \
  libqt5sql5-sqlite libqt5svg5 libqt5svg5-dev \
  libx11-dev libxext-dev libxrender-dev libxi-dev libgl1-mesa-dev \
  libxcb-xinerama0 libxkbcommon-x11-0 fonts-dejavu-core fonts-wqy-microhei tzdata
mkdir -p build-linux && cd build-linux
cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DKYLINMEMO_REQUIRE_X11=ON
cmake --build . -- -j"$(nproc)"
ctest --output-on-failure
```

以上写法与 Xenial 自带的 CMake 3.5.1 兼容（`-S/-B` 与 `--parallel` 需要 3.13+，这里不用）。`kylinmemo_core` 包含数据库、任务领域、调度和跨平台 IPC；`kylinmemo_ui` 包含 Qt Widgets 装配，可供 `test_ui` 链接；`test_tasks` 链接 core。Qt Network 的 `QLocalServer`/`QLocalSocket` 负责单实例唤醒。Qt DBus 和可选 D-Bus 适配器仅在 UNIX 且 `KYLINMEMO_WITH_DBUS=ON` 时编译；Windows 不需要 D-Bus。Linux 安装 `libx11-dev` 可保留 X11 平台扩展能力，用户快捷键策略由应用控制。

### 旧 Xenial Qt 5.5 的 SVG 图标退出崩溃与修复（`src/app/Branding.cpp`）

在 Xenial 的 Qt 5.5.1 上，品牌定制若给出 SVG 图标，`QIcon` 会通过**图形 SVG 图标引擎**（`libqt5svg5` 提供的 `iconengines/libqsvgicon.so`）按需渲染；旧实现把品牌 `QIcon` 存进静态缓存，退出时 `QIcon` 析构调用了已卸载插件的代码，进程以 **rc139** 结束（在 amd64 上用调试器与 SVG/无品牌 A/B 定位，ARM64 同样出现）。现在 `src/app/Branding.cpp` 通过 `qAddPostRoutine(clearIconCacheAtApplicationExit)` 在应用退出、插件卸载之前释放静态 `QIcon` 缓存；用 Qt 5.5.1 重新构建后，同样的品牌 xcb + fcitx 冒烟**退出码 0**，`branding` CTest 通过。同一轮修复后的最终体积与离线验证结果见[兼容性基线](kylin-development-workflow.md)的证据表（amd64 与 ARM64 QEMU 的 `test-runtime` 离线冒烟均已 rc=0）。

区分两种 SVG 支持：`libqt5svg5` 同时提供**无头 SVG 图片插件**（`imageformats/libqsvg.so`，把 SVG 光栅解码为图像，离屏可用）和**图形 SVG 图标引擎**（`iconengines/libqsvgicon.so`，`QIcon` 指向 SVG 文件时使用的可卸载插件）。内置默认品牌图标是预渲染 PNG（`Branding.h`：不依赖 qsvgicon 图标引擎），只有自定义 SVG 品牌图标走图标引擎，因此也只有它会触发上述退出问题。

另外，用户级安装器的 `check_stopped()` 在 `packaging/user-installer/transaction.sh` 中通过 `/proc/[0-9]*/exe` 判断受管进程是否仍在运行。ARM64 QEMU 下 `/proc/<pid>/exe` 指向模拟器而不是 `kylinmemo` 二进制，所以依赖它的规范化活跃进程套件无法在 QEMU 下按原断言运行；**不为测试削弱该守卫，也不改 Linux 生产代码**，真实 ARM64 归档/宿主机上的单独覆盖另行进行（记录时未完成）。

### Xenial Qt 5.5 上 CTest 的离屏字体目录（只影响测试）

Linux 的 CTest 以 `QT_QPA_PLATFORM=offscreen` 运行。Qt 5.5 的 `QBasicFontDatabase` 不会递归扫描发行版的字体子目录，所以在 Xenial 上离屏测试需要一个**扁平的 QPA 字体目录**。`CMakeLists.txt` 在配置阶段（`BUILD_TESTING=ON` 且 `Qt5Core` 版本低于 5.6 时）把官方系统包 `fonts-dejavu-core` 的 `DejaVuSans*.ttf` 与 `fonts-wqy-microhei` 的 `wqy-microhei.ttc` 复制到构建树内的 `<构建目录>/test-fonts/`，并**只给 CTest 的环境**追加 `QT_QPA_FONTDIR=<该目录>`；缺少这些字体时配置直接报错。`tzdata` 同样来自官方系统包。这个钩子不改变应用配置、不随安装包分发字体、不新增系统依赖，也不涉及任何应用 UI 改动；它仍在完善中，以 `CMakeLists.txt` 当前内容为准。Windows 侧对应地把 `QT_QPA_FONTDIR` 指向 `%WINDIR%/Fonts`。

## 运行时安装启动测试

此流程由 CI 执行；日常开发直接下载产物即可。修改打包逻辑后需要本地复现时可用以下命令。入口是 `packaging/test-runtime.sh`，分两个阶段：`--prepare` 在一次性基础容器里只安装 deb 声明的运行时 `Depends`（Qt 运行库、`tzdata`、基础图形库）与验证工具（Xvfb、D-Bus、字体、binutils），**从不安装编译器、CMake、qmake 或 Qt 开发包**；`--verify` 在 `docker commit` 后的镜像里断网运行。脚本只接受 Ubuntu 16.04 与 20.04，要求在容器内以 root 运行，并核对包名、严格版本（可用 `KYLINMEMO_EXPECT_VERSION` 钉住）、`Depends` 完整性、包内无 Qt 库与插件、`install-info.json`、网页资源、桌面入口与图标。

```bash
deb=dist/kylinmemo_1.3.1_amd64.deb
tarball=dist/kylinmemo_1.3.1_amd64_user-bundle.tar.gz

# 第一次冒烟：Ubuntu 16.04（Qt 5.5.1，glibc 2.23）
docker run --name kylinmemo-runtime-xenial --platform linux/amd64 \
  -v "$PWD":/src:ro -w /src ubuntu:16.04 bash packaging/test-runtime.sh --prepare "$deb"
docker commit kylinmemo-runtime-xenial kylinmemo-runtime:xenial
docker rm kylinmemo-runtime-xenial
docker run --rm --platform linux/amd64 --network none \
  -v "$PWD":/src:ro -w /src kylinmemo-runtime:xenial bash packaging/test-runtime.sh --verify "$deb"
docker run --rm --platform linux/amd64 --user 1000:1000 --network none \
  -v "$PWD":/src:ro -w /src kylinmemo-runtime:xenial bash packaging/user-installer/test.sh "$tarball"

# 第二次冒烟：Ubuntu 20.04（Qt 5.12.8，glibc 2.31），同一份 deb，只运行、不编译
docker run --name kylinmemo-runtime-focal --platform linux/amd64 \
  -v "$PWD":/src:ro -w /src ubuntu:20.04 bash packaging/test-runtime.sh --prepare "$deb"
docker commit kylinmemo-runtime-focal kylinmemo-runtime:focal
docker rm kylinmemo-runtime-focal
docker run --rm --platform linux/amd64 --network none \
  -v "$PWD":/src:ro -w /src kylinmemo-runtime:focal bash packaging/test-runtime.sh --verify "$deb"
docker run --rm --platform linux/amd64 --user 1000:1000 --network none \
  -v "$PWD":/src:ro -w /src kylinmemo-runtime:focal bash packaging/user-installer/test.sh "$tarball"
```

验证阶段断网执行 `dpkg -i`，检查包内动态库从系统路径解析，随后通过 Xvfb 启动应用，要求 `--smoke-test` 正常退出、SQLite 数据库已创建，且实际加载了系统的 xcb 和 SQLite 插件。用户级包测试以普通用户在同一镜像中完成安装、升级、卸载与真实 X11 启动，并确认浏览器不会被安装器误启动。把 `--platform`、镜像和文件名中的 `amd64` 换成 `arm64` 即为 ARM64 版本；在 Windows x64 上以 Docker 模拟运行，产物真实但不等于真机验收。Focal 容器里**不编译任何东西**。

## CI 与发布

GitHub Actions 的 Linux ARM64、Linux amd64 与 Windows x64 三个构建目标并行执行，均运行 CTest。当前代码的 Linux 期望 **13 套**（`tasks` `ui` `updates` `stats` `branding` `localweb` `webtaskapi` `todaywidget` `autostart` `webdesktop` `filterspec` `storage_v11` `legacyimport`）；Windows 期望 **14 套**（同样 13 套再加 Windows 专用 `lineplus`）。这些是当前代码的期望套数；当前测试与验证记录见[兼容性基线](kylin-development-workflow.md)证据表。Linux 两个架构各自使用原生 runner，只在 Ubuntu 16.04 LTS 容器中执行一次 `packaging/ci-build.sh`（系统 Qt 小包 + 用户级包，含 CTest）；随后用 `packaging/test-runtime.sh` 分别准备 Ubuntu 16.04 与 Ubuntu 20.04 的只含运行依赖的镜像，在 `--network none` 下断网验证同一份 deb 的安装与 X11 启动（第一次冒烟 glibc 2.23 / Qt 5.5.1，第二次冒烟 glibc 2.31 / Qt 5.12.8），再在两个镜像中以普通用户验证用户级包的安装、升级与卸载。对应 Artifacts 为 `kylinmemo-linux-arm64` 和 `kylinmemo-linux-amd64`（deb、`.deb.sha256`、用户级包及其 `.sha256`）。Windows 产出便携 ZIP 和当前用户安装 EXE，上传到 `kylinmemo-windows-x64`。

默认令牌仅有 `contents: read`。只有已有 `v*` 标签触发、且两个 Linux 架构和 Windows 的打包 job 都成功后，独立 release job 才获得 `contents: write` 并上传该次产物；普通分支上的 push、PR、手工运行不会创建 Release，也不会自动创建标签。

Qt 的 LGPLv3 文本、MD4C MIT 许可证、Twemoji CC-BY-4.0 全文与署名及第三方说明会随包保留。Qt 对应版本源代码可从 https://code.qt.io/ 获取；Linux 产物链接的是目标机系统 Qt，不再随包携带 Qt 或 fcitx 插件；彩色 Emoji 的固定版本和校验信息见仓库根的 `THIRD_PARTY.md`。

三个构建目标全部通过后，`update-bundle` 作业运行 `packaging/generate-update-manifest.py`，把两个 Linux 系统 Qt 小包与 Windows 安装版/便携版汇总为四个 `artifacts`，并把两个用户级包列入顶层 `userBundles`（共 4+2 个目标，不含 `bundled-qt`），生成内网更新发布目录 `updates/v2/stable/manifest.json` 与 `updates/files/<版本>/<平台>-<架构>-<形式>/`，上传为 `kylinmemo-update-bundle`；`RELEASE-INFO.json` 的 `ci.repository` 取自 CI 的 `GITHUB_REPOSITORY`。后续发布门禁要求它与部署时配置的 `KYLINMEMO_CI_REPOSITORY` 完全一致，该变量在两套 Compose（`server/compose.yaml` 与 `kylinmemo-deploy/docker-compose-prod.yml`）都必填，详见[内网软件更新](updates.md)。更新公告必须来自 `docs/release-notes/<版本>.txt`，缺失则不生成发布包；`v*` 标签构建还会校验标签与 `CMakeLists.txt` 项目版本严格一致。本地只验证单架构时，可对已有产物单独运行生成器（`--allow-partial linux` 也要求两个架构的系统 Qt 小包都在，且结果标记为 partial，不得发布）：

```bash
python -I packaging/generate-update-manifest.py --dist dist --version 1.3.1 \
  --output dist/update-release --allow-partial linux
```

包版本、安装身份与更新清单的约定见[内网软件更新](updates.md)；发布目录如何部署到内网服务器见 [server/README.md](../server/README.md)。
