# 内网软件更新

本文描述麒麟备忘录（KylinMemo）在可信局域网中的更新分发：发布服务、更新清单、客户端检查与安装，以及更名后新旧更新通道的分离。聚合使用统计见[统计说明](stats.md)。

## 目标与边界

- 更新服务器部署在用户自己的局域网内网宿主机上，Docker Compose 管理；**纯 HTTP，无 TLS、无证书、无发布签名**。SHA-256 只用于下载完整性校验，不承担来源认证；网络边界由内网可信性保证，服务不得暴露公网。
- 客户端始终本地优先：断网、服务器维护或检查失败不影响本地任务与清单的任何功能。
- 未来的账号与清单同步是**独立**的业务接口（`/api/v1/`），不复用更新协议；更新服务不依赖登录。客户端中 `UpdateService` 与未来的同步服务各自维护状态。
- 首版不做：长连接推送、后台强制安装、差分更新、管理后台、跨安装形式（deb ↔ 用户级包、安装版 ↔ 便携版）的自动切换。
- **更名后的通道分离**：新程序只读取新的 `/updates/v2/` 命名空间；旧程序（麒麟清单 / KylinList）继续读取冻结的 `/updates/v1/`，永远看不到也装不到新包。详见下文“新旧通道分离与隔离数据根”。

## 组成

```mermaid
flowchart LR
    CI[三构建任务 / 两个 Linux 系统 Qt 小包 + 两个用户包 + Windows GitHub CI] --> G[generate-update-manifest.py] --> R[完整 CI release]
    R --> P[投递到隐藏暂存目录] --> M[原子改名] --> S[data/incoming]
    S --> PUB[publisher watch 自动校验发布] --> F[data/public]
    F --> NG[nginx http 容器]
    K[KylinMemo 客户端] -->|HTTP /updates/v2/| NG
    NG -. 未来 .-> API[/api/v1/ 账号与同步/]
```

- `server/`：Compose 定义、nginx 配置与发布工具，部署与命令见 [server/README.md](../server/README.md)；`server/site/` 是同源产品首屏，直接读取 stable 清单提供下载与完整更新日志，客户端与网站的品牌覆盖见[品牌说明](branding.md)。
- `server/stats/`：聚合统计后端，按真实 IP 保存最新使用快照，并从 nginx 下载日志统计各版本实际 GET/200 次数；协议与隐私边界见 [stats.md](stats.md)。
- `kylinmemo-deploy/`：生产自包含离线部署目录，包含版本化镜像 tar、宿主 nginx、安装包和发布配置；tar 与运行数据不入库。
- `packaging/generate-update-manifest.py`：CI 在三目标构建通过后生成发布目录（含 manifest 与安装包）。
- 客户端：`src/app/updates/`（身份、协议、服务）、`src/platform/UpdateInstaller.cpp`（安装交接）、`src/ui/UpdateDialog.cpp`（界面）、`KylinMemoApp` 协调保存与安装。

## 更新清单协议

入口固定为 `<基础地址>/updates/v2/stable/manifest.json`；安装包地址为 `<基础地址>/updates/` 加上对应条目的 `path`。JSON 结构沿用 `schemaVersion 1`：更名只换了清单所在目录（`v1` → `v2`），老客户端因写死 `updates/v1/stable/manifest.json` 而与新通道彻底隔离。下例省略了另外两个 `artifacts` 与另一个 `userBundles` 条目。

```json
{
  "schemaVersion": 1,
  "channel": "stable",
  "version": "1.3.1",
  "publishedAt": "2026-12-28T08:00:00Z",
  "notes": "更新说明",
  "history": [
    {"version": "1.3.1", "publishedAt": "2026-12-28T08:00:00Z", "notes": "更新说明"}
  ],
  "artifacts": [
    {"platform": "linux", "arch": "arm64", "variant": "system-qt",
     "packageVersion": "1.3.1",
     "path": "files/1.3.1/linux-arm64-system-qt/kylinmemo_1.3.1_arm64.deb",
     "size": 591548, "sha256": "<64位小写hex>"},
    {"platform": "windows", "arch": "amd64", "variant": "setup",
     "packageVersion": "1.3.1",
     "path": "files/1.3.1/windows-amd64-setup/KylinMemo-1.3.1-Windows-x64-Setup.exe",
     "size": "<字节数>", "sha256": "<64位小写hex>"}
  ],
  "userBundles": [
    {"platform": "linux", "arch": "arm64", "variant": "user-bundle",
     "packageVersion": "1.3.1",
     "path": "files/1.3.1/linux-arm64-user-bundle/kylinmemo_1.3.1_arm64_user-bundle.tar.gz",
     "size": "<字节数>", "sha256": "<64位小写hex>"}
  ]
}
```

规则：

- `platform` ∈ linux/windows；`arch` ∈ arm64/amd64；`variant`：linux 只有 `system-qt`，windows 为 `setup`/`portable`。`bundled-qt` 是已退休的 variant，新命名空间的发布工具不接受它。`(platform, arch, variant)` 不得重复。更名前清单中的 `bundled-qt` 条目与六目标集合只在**旧栈**由旧部署与旧清单继续服务，不进入新栈，也不被新栈 publisher、生成器或下载打包工具兼容接受。
- 正式 release 的 `artifacts` 恰好四个标准 target：`linux-arm64-system-qt`、`linux-amd64-system-qt`、`windows-amd64-setup`、`windows-amd64-portable`；`userBundles` 必须恰好两个：`linux-arm64-user-bundle`、`linux-amd64-user-bundle`。`RELEASE-INFO.json` 的 target 集合必须与这 4+2 项完全一致：缺项、多出 `bundled-qt`、旧六目标组合或 partial 一律拒绝。
- `path` 形如 `files/<版本>/<platform>-<arch>-<variant>/<原文件名>`，禁止 `..` 与绝对路径；`packageVersion` 必须等于清单 `version`。
- `userBundles` 的条目字段与 `artifacts` 相同，只允许 Linux `arm64` / `amd64`，`variant` 固定为 `user-bundle`。清单协议解析上该字段可缺省（客户端缺省时按无用户版包处理），但当前 CI 正式 release 与发布门禁都要求两项齐全；用户级安装只从 `userBundles` 匹配身份，不会改用 `.deb`。
- 客户端只接受 `schemaVersion == 1` 且 `channel == "stable"`；未知字段忽略；结构错误整体拒绝，不进入安装流程。
- `history` 是可选的版本公告数组，每项含 `version/publishedAt/notes`，同版本不得重复，按版本数值升序。发布工具从 stable、归档与新 release 合并完整历史；回退也保留已知历史。客户端对旧服务器回退为顶层 `notes`。
- 客户端更新弹窗只列出“当前版本 < 公告版本 <= 目标版本”的历史，避免把已经装过的版本或回退后更高版本的公告混入本次更新。新通道的 `history` 从 1.3.1 起独立累计，不包含旧程序在 `/updates/v1/` 中的 1.0–1.3.0 公告。
- 服务端行为：清单 `no-cache`，安装包按版本路径 `immutable` 长缓存；同版本禁止原地替换内容，修正一律发新版本；撤回通过把 stable 指回历史归档清单实现。

## 版本与安装身份

- **CMake 项目版本是唯一版本来源**：程序内置、deb、Inno Setup、安装身份与发布清单全部取同一值；正式版本只接受三段 `X.Y.Z`（无前导零），按数字比较（`1.9.0 < 1.10.0`）。`v*` 标签必须严格等于 `v<项目版本>`，CI 校验。1.3.1 之所以不是 1.3.0 的改包，是因为 `v1.3.0` 标签及其 Release 资产已经存在且不可变，更名后的包必须使用新版本号。
- 打包阶段把 `install-info.json` 写入安装：系统 Linux 包放在 `/usr/share/kylinmemo/`，用户级包放在受管版本的 `share/kylinmemo/`，Windows 放在程序旁（ZIP 为 `portable`，安装器写入 `setup`）。客户端读取时核对产品 `kylinmemo`、平台、架构、版本与当前构建一致；缺失或不一致则禁用自动安装。旧程序的安装身份是 `kylinlist`，新程序不会把它当作自己。
- 它与数据库中的 `installation_id`（数据 UUID）无关。

## 客户端行为

- 生产构建默认服务器地址自 1.3.2 起改为 `http://143.147.10.31:8180`（1.3.1 及更早为 `:11924`，为与接管 8180 的新更新栈一致而调整），清单路径为 `/updates/v2/stable/manifest.json`，1.3.2 起用户无需手填；可在「备份与设置 ▸ 更新服务器」修改或恢复默认，显式留空即停用。该地址仍属于已确认的可信内网边界，不代表允许公网暴露。
- 检查时机：启动后约 10 秒后台首查、运行期间每 1 小时复查（检查中、下载中或已有通过校验待安装包时不重复后台检查）、「备份与设置 ▸ 检查更新」手动触发。手动与自动检查有明确来源，不会为同一次结果显示两个窗口。
- 自动检查发现新版会弹出更新对话框，列出从当前版本到目标版本之间、按版本升序排列的全部公告。「下载更新」只下载，不安装；包校验通过后才显示对应安装入口。「暂缓 7 天」或关闭该自动提醒后，期间所有新版本均不再自动弹窗，到期后的下一次自动检查恢复。手动检查不受暂缓影响。
- 可在更新服务器设置启用**后台预下载**（默认关闭）。暂缓只抑制提醒，不会安装更新；启用预下载时，后台检查仍可把新版下载好。下载流式写入数据目录 `updates/cache/`，核对大小、SHA-256 与文件格式；不跟随重定向。清单请求默认 10 秒超时，下载连续 30 秒无进展则停止。
- **只有用户确认安装，才开始退出交接。** 浏览器详情自动保存；未提交的快添、正在输入法组字、保存冲突或有草稿的页面未应答都会阻止交接。原生便签也必须保存。随后冻结写入、在 `updates/backups/` 保留最近三份 `.klb` 内容备份并复验安装包。任何一步失败都不继续安装。
- **Linux 用户级包 / Windows Setup**：独立助手等待旧进程退出并取得单实例锁，不强杀旧程序。用户级包复用暂存、启动自检和安装目录原子切换；Windows 等待 Setup 完成。助手再启动应用，待目标版本实际初始化才提示成功并清理缓存。失败则保留包供重试。内网 HTTP 和 HTTPS 使用同一交接流程，SHA-256 校验的是下载完整性，不是发布者身份。
- **`.deb` / 便携 ZIP**：`.deb` 交给系统图形安装器处理授权，结果由下次启动确认，不承诺自动重启；ZIP 只打开文件所在位置，应用不因此退出，用户手动替换。旧机双击 deb 图形安装失败时，改用用户级包的图形安装器，无需 root；不是双击压缩包直接安装。更名前的旧用户版（`kylinlist`）与新程序是不同安装，新程序不会接管它的在线交接。
- `.klb` 备份覆盖任务、笔记与附件，不含桌面布局与全部本机设置；它是更新前的内容备份，不是完整回滚方案。新程序的 `.klb` 内嵌格式串 `KylinMemo.Entities`，与旧程序的 `KylinList.Entities` 互不兼容。

### 测试钩子（仅测试/开发用）

| 环境变量 | 作用 |
|---|---|
| `KYLINMEMO_UPDATE_INSTALL_INFO_PATH` | 指定 install-info.json 路径，供开发构建注入测试身份 |
| `KYLINMEMO_UPDATE_FAKE_INSTALLER` | 指定脚本代替系统安装器执行交接（脚本以安装包路径为唯一参数） |
| `KYLINMEMO_DATA_DIR` | 隔离数据目录（含 updates/cache、updates/backups） |

## 新旧通道分离与隔离数据根

- 新栈是独立部署，它自己的 nginx（`server/nginx.conf`）**只服务 `/updates/v2/` 与 `/updates/files/`**；对 `^/updates/v1(?:/|$)` 精确匹配返回 **`404` 与 `Cache-Control: no-store`**。这是故意的返回 404，**不是重定向、别名或回退**：新栈不提供 v1 清单，也不读取旧数据根。旧程序拿到的要么是旧栈继续提供的冻结 v1，要么在直接访问新栈地址时得到明确的 404，绝不会得到 v2 清单。
- 旧部署与旧安装包**分开保持原样**：旧栈继续从它自己的旧数据根提供冻结的 `/updates/v1/stable/manifest.json`（更名前最后一次发布）与旧安装包，不做修改、不停止、不把目录合并进新根。本次也没有任何自动交接：旧客户端的默认配置与网络路径不会自动切到新栈，也不会因此看到新包。
- **共享 URL 前缀不等于共享数据根**：新旧安装包路径都以 `/updates/files/` 开头（`files/<版本>/<平台>-<架构>-<形式>/<文件名>`，端点布局保持不变）。只是 URL 前缀相同，根目录并不共享：新文件在**新数据根**的 `public` 下，旧文件在**旧数据根**里。单看一个文件请求 `/updates/files/...`，必须由收到它的那台 nginx 决定回源到哪个根。
- **若将来要同一公开地址同时服务新旧，必须单独授权并做部署侧路由**：要求新栈和旧栈各自使用独立数据根、各自绑定**不同的回源端口**（两套 upstream bind ports）。宿主 nginx 不能只写一条 `proxy_pass` 到其中一个栈，而必须同时满足两类规则：把 `/updates/v1/` 与旧清单涉及的旧安装包文件 URL（`/updates/files/<旧版本>/...`）一并路由回旧栈/旧根，把 `/updates/v2/` 与新版本的文件 URL 路由到新栈/新根（可按版本目录区分新旧文件路径，或在新栈不存在的旧版本路径上回源旧栈）。
- 仓库里随附的示例宿主配置 `kylinmemo-deploy/host_nginx.conf` 只是模板：它目前是 `listen 8180`（接管原旧栈端口）、`location /` 全部 `proxy_pass` 到单个回源 `HTTP_PORT`（示例默认 18081）。**不要假定它开箱就能同时服务 v1 与 v2**：原样套到新旧共存的主机上会把 v1 和旧文件请求也转给唯一的上游，若上游是新栈就会得到 404、旧包下载也会失败。切换宿主路由属于单独授权的生产变更，本次未做任何修改。
- 历史上已随生产部署的 publisher 镜像只认更名前的六目标 release，不能处理当前四目标 + `userBundles` 的发布目录。新命名空间上线前，必须先用当前 `server/tools/publish.py` 重新打包升级后的服务端镜像（`kylinmemo-deploy/package-images.sh`）并在新数据根上验证，这是后续单独授权的操作，**不是本次更名的一部分，也不对现有生产做任何变更**。
- GitHub 侧同理：更名前各 `v*` 标签的 Release 资产保留旧名 `kylinlist_*`，新版本只以 `kylinmemo_*` 发布，不替换、不删除旧资产。
- 相邻的离线 APT 项目本次只被读取，未改动，其既有源与交付方式不变；它目前仍按旧 CI 元数据、路径与包名（`kylinlist`）取包。把新的官方 `kylinmemo` deb 接入该离线 APT 项目是后续单独变更；接入后两台已知麒麟机器可以引用同一份 ARM64 deb。本次不在相邻仓库做任何写入。

## 发布流程

1. GitHub CI 在 Windows x64、Linux ARM64、Linux amd64 构建通过后，运行生成器产出两个 Linux 系统 Qt 小包、两个架构的用户级包、Windows 安装版/便携版及 `updates/v2/stable/manifest.json`，并上传为 `kylinmemo-update-bundle`；更新公告必须来自 `docs/release-notes/<版本>.txt`。RELEASE-INFO 记录 run、workflow、headSha 等溯源字段；标签发布仍校验 tag 与版本一致并附到 GitHub Release。
2. 开发机用 `python -I kylinmemo-deploy/fetch_ci_release.py <RUN_ID> <新目录>` 下载并交叉核验指定 CI 运行，再执行 `bash kylinmemo-deploy/package.sh <目录>`。该入口拒绝 partial、缺项或本地手工包（接受集合同样严格是 4 个标准 target + 2 个 `userBundles`），只生成带 SHA256SUMS 与 READY 的 incoming，不编译客户端、不构建服务端镜像。
3. 把结果复制到**新数据根**的 `data/incoming/.kylinmemo-<版本>.uploading/`，完成后在同一文件系统原子改名为正式版本目录。常驻 publisher 自动校验 CI 来源、校验清单、manifest 与安装包，安装文件、合并完整 history 并原子替换 stable。无需手动 publish、重启服务或更新服务端镜像。
4. 回退用显式 `publisher rollback [--to <版本>]`；watch 的一次性消费状态保证回退后不会被旧 incoming 自动升回。publish/rollback/watch 共用跨进程锁。安装包发布与服务端镜像升级由 `kylinmemo-deploy/package.sh` / `kylinmemo-deploy/package-images.sh` 分开执行。

### 发布门禁的 `KYLINMEMO_CI_REPOSITORY`

新栈在可执行代码里不写死任何远端仓库 slug；发布门禁期望的 GitHub 仓库必须由部署者显式配置为**实际的** `owner/repo`（官方仓库目前是 `hualiyexi/kylinnote`，若仓库迁移要同步改成新位置）：

- **两套 Compose 都必填**：开发 `server/compose.yaml` 通过 `${KYLINMEMO_CI_REPOSITORY:?set KYLINMEMO_CI_REPOSITORY in .env}` 传入，生产 `kylinmemo-deploy/docker-compose-prod.yml` 通过 `${KYLINMEMO_CI_REPOSITORY:?set KYLINMEMO_CI_REPOSITORY in .env.prod}` 传入。`.env` / `.env.prod` 里留空或未设置时，`docker compose` 在解析阶段就会报错拒绝启动，而不是起来再放过。
- **失败关闭**：publisher 容器内没有 git 远端可探测。`server/tools/publish.py` 的 `expected_ci_repository()` 要求 `KYLINMEMO_CI_REPOSITORY` 非空且匹配 `owner/repo`（`^[^/\s]+/[^/\s]+$`），否则抛 `PublishError`。门禁会核对 RELEASE-INFO：`ci.repository` 必须等于该值，`ci.runUrl` 必须为 `https://github.com/<它>/actions/runs/<runId>`，`ci.workflowPath` 必须为 `.github/workflows/build.yml`，`ci.eventName` 只能是 `push` 或 `workflow_dispatch`（PR 不可发布），`partial` 为 `false`，`gitSha` 等于 `ci.headSha`，版本等于目录版本。
- **作用范围**：它约束 publisher 的发布门禁（校验、发布、watch）以及开发机侧 `fetch_ci_release.py` / `package.sh` 的下载与打包核验。后两者取期望仓库的顺序是：显式 `KYLINMEMO_CI_REPOSITORY` → CI 环境的 `GITHUB_REPOSITORY` → 本地 `git config --get remote.origin.url`；三者都没有则报错。CI 中的清单生成器 `generate-update-manifest.py` **不读** `KYLINMEMO_CI_REPOSITORY`，而是把 GitHub 的 `GITHUB_REPOSITORY` 写入 `ci.repository`，之后由 publisher 与配置的 `KYLINMEMO_CI_REPOSITORY` 比对一致才发布。测试夹具同样靠显式注入 `KYLINMEMO_CI_REPOSITORY` 指定夹具仓库，不访问真实网络。

日常发布不经过 GitHub 之外的外部服务；服务器无需访问公网。所有业务数据使用宿主 bind mount，不使用 named/anonymous volume。完整操作见 `kylinmemo-deploy/README.txt`。

## 已经验证到什么程度

### 1.3.1 验证记录（截至本地阶段性验证）

以下已填写的既有本地测量属于 **pre-logo / pre-automatic-import 证据**（新 logo/默认品牌、头像与托盘偏好、自动导入等变更合入之前）；本轮新增结果已在行内标明。**当前 Web 组合（`npm test` 239/239、生产构建与 Chrome 78 浅 749/749 / 深 750/750）通过；Windows 最终聚合 CTest 14/14 通过**（首次 13/14 的 schema v6 发布重命名失败已定位修复，作为历史记录保留在下表）。CI 三目标结果与真机试用未取得，不作 CI 声明。

| 验证项 | 结果 |
|---|---|
| Windows `updates` CTest（清单解析、目标选择、身份、假安装器交接、与生成器同形的清单） | **本地通过**：Windows 全部 CTest **13/13**（最终构建，Qt 5.12.8 / MinGW 7.3），`updates` 套包含在内；CI Windows 作业待验证（pre-logo / pre-automatic-import 测量） |
| 生成器纯函数测试计数（`test_update_manifest_generator.py`，含 `dpkg-deb` 相关项） | **65/65 通过**（WSL Ubuntu 24.04，使用真实 `dpkg-deb`；含 `dpkg-deb` 的 6 项用例全部实际运行） |
| 生成器端到端产出 4 目标 + `userBundles` 发布目录与 RELEASE-INFO | 已在下方完整合成链路中实际生成并被后续环节逐项核验通过；独立单测计数见上一行 |
| `server/tools/test_publish.py`（严格四目标 + 两用户包门禁、退休 `bundled-qt` 拒绝、`KYLINMEMO_CI_REPOSITORY` 失败关闭、watch、回滚、锁） | **120/120 通过**（Linux 容器） |
| `fetch_ci_release.py` 下载与交叉核验测试（本地 fake gh） | **58 项通过** |
| `package_release.py` / `package.sh` 打包门禁测试 | **15 项通过** |
| 统计服务 `test_stats.py` | **69 项通过** |
| 完整本地合成 release 链路：生成器 → CI 元数据 → 打包 → fake gh 下载核验 → 全新数据根上 publisher watch | **通过**：4+2 目标合成 release 在 fresh root 上完成打包、下载核验并被 watch 自动消费发布（本地隔离演练，非生产）。另验证：连续 **3 个版本**的 `history` 在回退后仍被保留；**缺失 payload 的候选在 stable 被改动之前即被拒绝** |
| nginx 行为（新栈） | **通过**：`/updates/v2/` 返回 `200` 且 `Cache-Control: no-cache`；共享前缀下的安装包 `/updates/files/...` 返回 `200` 且 `immutable` 长缓存；`/updates/v1/...` 返回 `404` 且 `no-store` |
| 产品首页静态资源与下载链接 | **真实 Chrome 78（78.0.3904.108）验证通过**：首页按 v2 清单列出 6 个下载链接（4 个 `artifacts` + 2 个 `userBundles`），可用且不出现 v1（pre-logo / pre-automatic-import 测量） |
| 新客户端对 `/updates/v2/` 的实际检查/下载/安装交接 | 待验证（协议单测归入上面的 Windows CTest） |
| 最终素材后的 Web 组合与站点/下载验证 | **通过**：`npm test` 239/239、生产构建（CSS/语法/严格 CSP）通过；Chrome 78 浅 749/749、深 750/750、零警告/错误（确认本地内置头像三色可选、刷新保持、已上传保留及“已上传”切换、恢复默认）；静态下载站点夹具见下一行；托盘/品牌 Qt 测试见[兼容性基线](kylin-development-workflow.md) |
| Windows 最终聚合 CTest 与首次失败处置 | **14/14 通过**（95.57 s，`legacyimport` 14.66 s；`.tools/kylinmemo-131-final/windows-fixed-ctest.log`）。**首次 13/14 历史**：合成迁移 schema v6 发布失败一次（同一 TEMP/TMP 下 Windows 非替换 `MoveFile`）；修复为仅对 sharing/access-denied 的有界可取消重试并保留暂存/源锁；定向 schema6 **30/30**（含 3 次实际恢复 error5）、确定性 Win32 sharing32 用例（释放后导入、取消/空目标保持、并发目标不被覆盖）全部通过；CI 未取得，不作 CI 声明 |
| Chrome 78 静态下载站点夹具（最终素材后） | **通过（局部/低层）**：最终素材后的静态下载站点夹具通过（品牌麒麟备忘录，v2 清单命中 1、v1 命中 0，6 个下载链接、2 个用户级包选项，未提 bundled-qt）；证据 `.tools/kylinmemo-131-final/site-chrome78.log`；不是全量 Chrome 78 验证 |
| 自动导入器最终应用与定向 CTest；Linux 合成 HOME 后台暂缓/隔离冒烟 | **通过（局部/低层）**：Windows Qt 5.12.8 与 Xenial amd64 Qt 5.5.1 离线通过最终导入器应用 + 定向 CTest（合成旧库 schema v5–v9/11，失败/取消/附件检查）；真实新可执行文件在合成 Linux HOME 下 `--background` 暂缓且不创建目标数据目录，隔离 `--smoke-test` 不改变旧 sentinel 文件 |
| Xenial 真实前台首启对话框与“导入”确认端到端 | **通过（离线 Xenial Qt 5.5.1 Xvfb，非真实麒麟）**：真实前台对话框经真实 XTEST 点击 `导入` 后完成导入；新库 schema v11、任务/正文与附件元数据匹配；被引用附件与嵌套隐藏孤儿文件已复制；源数据库与 `attachments/` 字节级不变，旧程序锁已释放。此前 Escape 与默认 Return 不导入（目标目录不存在、旧库不变）亦已验证；不代表真实银河麒麟实测 |
| 早期 GitHub Actions 失败/取消记录（尚无最终成功） | 早期两次 Linux Qt 5.5.1 编译不匹配已修复：52332018089 为 `LegacyImport.cpp` 在非 const `QDir::rename` 上使用 const `QDir` 编译失败（Linux arm64/amd64）；52332848241 为 `tests/tst_branding.cpp:822` 使用 Qt 5.5 没有的 `QImage::pixelColor` 编译失败（Linux arm64/amd64）；**尚无最终 Actions 成功，不作 CI 通过声明** |
| 升级后的服务端镜像重新打包并在新根离线导入 | 未进行（后续单独授权） |
| 生产宿主路由/切换到新命名空间（含未来新旧共存的路由设计落地） | 未进行（后续单独授权，不是本次变更） |
| 真实银河麒麟上的 deb 图形安装器 / 用户级图形安装 / 飞腾真机 | 未进行，由用户实机确认 |

### 更名前历史验证（仅作背景）

1.3.0（2026-11-14）：Windows 五套 CTest 通过；Ubuntu 20.04 构建 amd64/arm64 的 system-qt 与 bundled-qt 四个 deb 并通过 CTest、包内版本/ELF/install-info 核对；发布工具 99 项、统计服务 69 项、清单生成器 55 项、CI 下载工具 45 项与 release 打包器 8 项测试通过；本地 1.2.0 → 1.3.0 发布与自动发布链路（隐藏暂存不发布、原子改名后自动切换、合并 history、显式回滚不升回）实测。1.2.0（2026-11-13）：功能分支手动派发 CI [运行 43470023611](https://github.com/hualiyexi/kylinnote/actions/runs/43470023611) 三目标通过并产出六件套发布目录。这些都是旧路线、旧六目标形状下的结果，不能代替 1.3.1 四目标形状与新命名空间的验证。

## 测试

- `tests/tst_updates.cpp`：版本解析与比较、清单校验各类错误、目标选择、安装身份、待安装判定、文件校验、`UpdateService` 检查/下载/取消/停滞/超时/哈希与大小不符（本地 HTTP 夹具）、基础地址前缀、假安装器交接，以及一份与生成器输出同形的清单解析——它把生成器与客户端之间的协议契约固定下来。
- `server/tools/test_publish.py`：发布工具的校验、幂等、拒绝规则与回滚，以及 READY/SHA256SUMS、CI 门禁、watch 状态、版本顺序、跨进程锁和崩溃恢复。针对退休 `bundled-qt`、缺项、旧六目标组合和未配置/非法 `KYLINMEMO_CI_REPOSITORY` 的测试断言的是**拒绝**（含错误消息匹配），不是兼容接受。
- `packaging/test_update_manifest_generator.py`：生成器纯函数校验，固定四个 `artifacts` 与两个 `userBundles` 的目标集合和路径规则，退休 variant 走拒绝路径；完整发布目录在 CI 的 `update-bundle` 作业中验证。
- CI 保留既有三目标构建、CTest、安装启动检查；新增发布归档生成与 tag 校验。
- 覆盖安装（旧 deb → 新 deb）与升级数据保留断言由打包脚本测试与 CI 安装检查承担；真实麒麟上的图形化安装器行为（授权窗口、关联打开）在虚拟机/真机试用时确认。

### 已知风险

Windows 的 `ui` 测试在 CI 上出现过“进程异常退出、日志为空”的偶发失败，本地与随后的重跑均通过，尚未定位到具体用例。测试已在 `initTestCase` 里关闭 stdout 缓冲，以后再发生会留下崩溃前的完整进度，便于定位；不要把它当作可通过重跑忽略的常规噪声。

## 与数据兼容的关系

更新不会覆盖任务数据库。同一产品线内，新版首次启动时按[数据模型](data-model.md)中列出的兼容范围迁移旧库；后续任何 schema 变更都必须随版本提供迁移与失败处理，并通过旧库升级测试。安装取消不改变用户任务数据；安装前保留的 `.klb` 是内容备份，不是数据库降级方案。

**更名不是升级**：除首次使用时经用户确认的旧数据自动导入外，新程序不读取旧程序的 `~/.local/share/kylinlist/`，也不导入旧 `.klb`；同一产品线内它只在自己打开的数据库内执行 v5–v9 → v11 的 schema 升级。自动导入只在**首次前台启动**且新数据目录**全新、空、未初始化**时提供；只识别旧应用的标准默认位置（Linux `~/.local/share/kylinlist/kylinlist.db`，Windows 为旧程序标准 `AppLocalDataLocation`；**不识别**便携版或 `--data-dir` 覆盖）。前台首启提供 `导入`、`不导入，开始使用`、`退出，下次决定`（默认/关闭窗口即退出，不创建数据库；选择 `不导入，开始使用` 后新目录初始化，后续不再自动提示）；后台启动遇到旧数据候选一律暂缓到下次前台启动且不创建数据库；隔离开发与 `--smoke-test` 不走自动导入。旧程序仍在运行、数据库被锁或复制校验失败时保留旧数据且不自动初始化新库，对话框提供 `重试`；完全退出旧程序后再试，若旧程序异常退出、有残留锁或旧库存在未处理回滚日志（`-journal`）/无法校验的 WAL，先用旧程序打开旧库并正常退出，再重试导入。导入先在暂存区复制、探测与升级，确认后从同一文件系统原子发布数据库与整个 `attachments/`（文件名不变）；不合并、不复制设置/自启/缓存，旧程序与旧数据保留；新数据目录已有内容时直接跳过导入。完整说明见 [README](../README.md)“数据位置与更名迁移”，两处口径一致。

**自动导入（以及任何自行手工搬运）只适用于兼容的主线数据库。** 范围是 schema **v11**，或 **v5–v9**（在暂存副本/复制件上逐级事务升级到 v11，失败则回滚并拒绝打开）。旧 `build/1.0.x` 的 **schema 10 被有意拒绝且不改写**（对应 `src/db/Database.cpp` 中的明确提示“请单独核查映射”），**v4 及更早的旧产品文件不支持**。用对应的旧版程序恢复这类 `.klb`，只会还原出该旧版自己的数据库格式，**不会**把它转换成主线格式，因此不要把“先恢复再手工复制”当作 schema 10 的迁移方案；遇到这两类库请保留原件，按 [docs/data-model.md](data-model.md) 的兼容范围单独核查。既有测试边界（schema 10 单独拒绝、v5–v9 逐级升级与失败回滚）保持不变。**（pre-logo / pre-automatic-import 证据）手工复制路径的本地合成冒烟（Windows，部署版应用 + 直接启动共 4 次全部通过）**：只复制主 DB（A 组）时任务行与附件元数据行仍在，但附件文件字节不存在，已证实不足；同时复制 `kylinlist.db`→`kylinmemo.db` 与整个 `attachments/`（文件名不变，B 组）时附件大小与 SHA-256 完全一致，数据库文件字节未被改动，`application_id`、`user_version=11`、schema 均不变，`integrity_check` 与外键检查通过，任务行保留，原旧库哈希未变。证据在 `.tools/migration-smoke-20261228-2024/result.json`。这只是含 1 条任务、1 个附件的合成夹具验证（源库为 v11，未触发 v5–v9 升级），不是真实用户数据或麒麟实测；**自动导入流程的本轮实际结果待运行后补充（尚未验证）**。
