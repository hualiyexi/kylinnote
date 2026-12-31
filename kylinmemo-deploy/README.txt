========================================
KylinMemo 可信内网生产部署
========================================

安全边界：纯 HTTP、无鉴权，只允许可信内网访问，严禁暴露公网。
统计只上报聚合数量；服务器按 IP 识别用户，同一 IP 只保留最新快照。
聚合结果由管理员自行访问 /s/，首页无入口，API 不返回 IP 明细。

本目录是麒麟备忘录（KylinMemo）新栈的部署文件。目录名随仓库更名；
若检出时目录仍叫 kylinlist-deploy，下文的 kylinmemo-deploy 均指该目录。

核心原则：
1. 客户端安装包只使用 GitHub Actions 的 kylinmemo-update-bundle，不在开发机编译。
2. 日常更新只投递 release 目录；publisher 常驻监视并自动发布，不重启服务。
3. 服务端镜像只在服务自身变化时单独打包，版本号不与客户端版本绑定。
4. 清单、安装包、统计 SQLite、品牌和 nginx 日志全部使用宿主 bind mount，
   不使用 Docker named/anonymous volume。容器 stdout 的 json-file 日志不是数据卷。
5. 新栈必须使用全新的独立数据根；更名前的旧栈（/updates/v1/、旧 kylinlist
   目录与旧数据根）保持原样，不修改、不别名、不把旧发布目录复制进新根。

----------------------------------------
零、更名后的新旧栈分离（先读）
----------------------------------------

- 客户端：新程序 KylinMemo 读 /updates/v2/stable/manifest.json，安装包在
  /updates/files/...；旧程序 KylinList 读 /updates/v1/stable/manifest.json。
  新栈的 nginx 对 /updates/v1 直接返回 404，老客户端在这里只会得到明确错误，
  绝不会看到或装到新包。
- 数据根：新栈的数据目录（incoming/public/archive/stats/branding/logs）必须
  与旧栈完全分开。下面以 /opt/kylinmemo/ 为例，更名前的 /opt/kylinlist/ 在新栈部署并验证
  成功之前一律不动；验证成功后再按第二节第 6 步停止旧栈并删除旧部署目录。
- 服务端镜像：已随生产部署的旧 publisher 镜像只认旧的六目标 release，不能处理
  当前四目标 + userBundles 的发布目录。新栈上线前必须用当前源码重新打包镜像
  （见第二节），并在新根上验证。这是后续单独授权的生产操作，不是本次更名的
  一部分；在此之前不对现有生产做任何变更。
- 端口与切换（2026-12-31 用户确定）：新栈直接接管对外端口 8180，不使用 11924/8181。
  顺序是“先并行、后切换、再清理”：先在旧栈运行时启动新栈（回环 127.0.0.1:18081），
  验证通过后把旧 kylinlist.conf 移出 conf.d、装入本包的 kylinmemo.conf（listen 8180
  回源 18081）并 reload，此时 8180 即切到新栈（秒级，容器无需重启）。新栈验证成功
  后，停止旧 kylinlist compose 栈并删除旧部署目录 /opt/kylinlist（及服务器本地旧
  kylinlist-deploy 目录）。删除后不可恢复：旧统计 SQLite、冻结的 v1 清单和旧安装包
  随之删除，G 盘 kylinlist-deploy/ 与两个 backup 目录保留作离线留存。
- 客户端地址后果：切换后，1.3.1 客户端编译默认地址仍是 http://<主机>:11924
  （Settings.cpp:151），新装 1.3.1 客户端须在「设置→更新服务器」手动改为
  http://<服务器>:8180，后续版本应把编译默认改为 8180 再出包。此前手填过 :8180 的
  旧 KylinList 客户端，在 8180 切到新栈后请求 /updates/v1/ 会收到 404（新栈只服务
  v2 与 files，不混发旧 v1 清单，也不会让旧客户端误装新包）。
- GitHub：更名前各 v* 标签的 Release 资产保留旧名 kylinlist_*，不替换、不删除。

----------------------------------------
一、日常发布：CI 下载 → 本地打包 → 拷贝
----------------------------------------

1) 在 GitHub Actions 确认目标 build.yml 运行的全部 job 成功，复制 RUN_ID。
   只选本仓库的 push / workflow_dispatch 运行，不使用 Pull Request 或 fork 运行。
   在开发机仓库根目录执行（需要本机已有 gh 和 Python）：

   python -I kylinmemo-deploy/fetch_ci_release.py RUN_ID dist/ci-release
   bash kylinmemo-deploy/package.sh dist/ci-release

   fetch_ci_release.py 会核验 GitHub run、workflow、headSha，并安全解压到全新目录。
   package.sh 只校验并复制 CI release，不编译客户端，也不构建/导出服务端镜像。
   RELEASE-INFO 必须来自完整 CI：恰好四目标（linux-arm64-system-qt、
   linux-amd64-system-qt、windows-amd64-setup、windows-amd64-portable）加清单中
   userBundles 的两个用户包；旧六目标或 bundled-qt 会被明确拒绝。partial=true
   或本地手工包也会被拒绝。
   清单路径为 updates/v2/stable/manifest.json。

   CI 更新公告来自源码中的 docs/release-notes/<版本>.txt；服务器自动合并历史公告。

2) 打包结果：

   kylinmemo-deploy/data/incoming/kylinmemo-<版本>/
     updates/...             安装包与 v2 原始清单
     RELEASE-INFO.json       CI 来源与文件信息
     SHA256SUMS              逐文件完整性校验
     READY                   最后生成的就绪标记

3) 复制到生产机的新数据根时，先使用同文件系统内的隐藏暂存目录：

   /opt/kylinmemo/data/incoming/.kylinmemo-<版本>.uploading/

   整个目录复制完成并确认无写入后，在生产机执行一次原子改名：

   cd /opt/kylinmemo/data/incoming
   test ! -e kylinmemo-<版本>     # 已存在时先移走旧失败目录，不要嵌套覆盖
   mv -T .kylinmemo-<版本>.uploading kylinmemo-<版本>

   必须先隐藏暂存、后改名。publisher 只消费带 READY/SHA256SUMS 的正式目录，
   不读取 .uploading。不要直接向正式目录边复制边发布。

4) publisher 自动校验 CI 来源、SHA256SUMS、manifest 和安装包哈希，然后安装文件、
   合并 history 并原子替换 stable。无需执行 publish 命令，无需 restart/up。

   查看状态：

   cd /opt/kylinmemo
   docker compose --env-file .env.prod -f docker-compose-prod.yml logs -f publisher
   curl http://127.0.0.1:18081/updates/v2/stable/manifest.json
   curl -o /dev/null -s -w '%{http_code}\n' http://127.0.0.1:18081/updates/v1/stable/manifest.json   # 预期 404

   每个输入目录写 .publish-state.json。succeeded/failed/skipped 不会每轮重复处理；
   修复失败输入时，先移走该 failed incoming，再重新投递一个完整的新目录。
   同版本安装包仍禁止原地替换。旧版本自动投递只会 skipped，不会自动降级。

----------------------------------------
二、首次部署或服务端镜像升级
----------------------------------------

仅首次部署，或 nginx/publisher/stats 代码、配置发生变化时执行：

  bash kylinmemo-deploy/package-images.sh <服务端镜像版本>

该脚本只构建/导出 kylinmemo-http、publisher、stats 三个服务端镜像，
不读取 CMake 客户端版本，不生成 incoming。输出：

  images/kylinmemo-http-<镜像版本>.tar
  images/kylinmemo-publisher-<镜像版本>.tar
  images/kylinmemo-stats-<镜像版本>.tar
  images/SHA256SUMS

首次部署：
1) 准备 CI release（见第一节），并生成服务端镜像包。
2) 把本目录复制到生产机的新位置，例如 /opt/kylinmemo/。
   从开发工作区复制时排除本机运行数据与配置，避免把演练数据带上生产：

   rsync -a --exclude 'data/' --exclude '.env.prod' --exclude '.publisher.lock' \
     kylinmemo-deploy/ <用户>@<生产机>:/opt/kylinmemo/

   生产机先建好 data 子目录并交给部署用户：

   sudo mkdir -p /opt/kylinmemo/data/{incoming,public,branding/site,stats,logs}
   sudo chown -R "$USER":"$USER" /opt/kylinmemo

   再把已打包的 release 目录单独投递到 data/incoming/（见第一节第 3 步）。
   不要从旧栈的 /opt/kylinlist/data 复制 public、incoming 或统计数据库。
3) 导入镜像并核对：

   cd /opt/kylinmemo
   (cd images && sha256sum -c SHA256SUMS)
   docker load -i images/kylinmemo-http-<镜像版本>.tar
   docker load -i images/kylinmemo-publisher-<镜像版本>.tar
   docker load -i images/kylinmemo-stats-<镜像版本>.tar
   (cd data/incoming/kylinmemo-<客户端版本> && sha256sum -c SHA256SUMS)

4) 配置并启动：

   cp -n .env.example .env.prod
   编辑 .env.prod：KYLINMEMO_IMAGE_VERSION=<镜像版本>、HTTP_PORT=<新栈端口，默认 18081>，
   以及必填的 KYLINMEMO_CI_REPOSITORY=<owner>/<repo>（实际 GitHub 仓库；publisher
   容器内无法探测 git 远端。未设置或留空时 docker compose 在解析阶段就报错，
   整个服务栈都不会启动，而不是启动后才拒绝发布；格式非法时 publisher 拒绝发布）。
   新栈不得与旧栈共用端口或数据目录；若修改回源端口，也同步修改 host_nginx.conf
   的 proxy_pass（本包固定回环 18081、宿主 nginx 对外 8180，见第零节）。
   docker compose --env-file .env.prod -f docker-compose-prod.yml up -d
   curl http://127.0.0.1:<新栈端口>/healthz
   curl http://127.0.0.1:<新栈端口>/api/v1/stats/healthz

   publisher 随 Compose 常驻；首次启动时自动消费已就绪的 incoming。
   生产容器只绑定 127.0.0.1，不对外直接开放。

5) 切换宿主 nginx 到 8180（须先通过第 4 步回环验证，并经用户授权）：\n\n   旧栈此时仍在跑并监听 8180，回环 18081 已就绪。一个端口只能由一个 server 监听，\n   因此先把旧 kylinlist.conf 移出 conf.d（不是删，先移到 conf.d 之外留作回滚），\n   再装入本包的 kylinmemo.conf（listen 8180 -> 127.0.0.1:18081）：\n\n   sudo mkdir -p /etc/nginx/retired-kylinlist\n   sudo mv /etc/nginx/conf.d/kylinlist.conf /etc/nginx/retired-kylinlist/kylinlist.conf\n   sudo cp host_nginx.conf /etc/nginx/conf.d/kylinmemo.conf\n   sudo nginx -t && sudo systemctl reload nginx\n   curl http://127.0.0.1:8180/healthz\n   curl http://127.0.0.1:8180/updates/v2/stable/manifest.json\n   curl -o /dev/null -s -w '%{http_code}\n' http://127.0.0.1:8180/updates/v1/stable/manifest.json   # 预期 404\n\n   防火墙 8180 此前已对内网放行（2026-12-28 现场验证可达），仍应从一台内网机器实测\n   http://<服务器>:8180/ 与 v2 清单可访问。\n   若 8180 切后异常且旧栈尚未删除，立即回切：删掉 conf.d/kylinmemo.conf，把\n   /etc/nginx/retired-kylinlist/kylinlist.conf 移回 conf.d/，再 nginx -t + reload，\n   旧栈（仍在回环 18080 运行）即恢复对外服务。\n\n6) 新栈部署成功后：停止并清理旧 kylinlist（不可逆，须在用户确认新栈成功后执行）：\n\n   前提：新栈在 8180 的回环与内网机器访问均验证通过。\n   a) 停止旧栈三容器并删除其网络（在旧数据根目录内执行，不动 kylinmemo）：\n        cd /opt/kylinlist\n        docker compose --env-file .env.prod -f docker-compose-prod.yml down\n        docker ps -a --filter 'name=kylinlist' --format '{{.Names}} {{.Status}}'   # 期望无运行中旧容器\n   b) 删除旧部署/数据目录与服务器本地旧部署目录（删除后不可恢复；如需服务器本地再留一份\n      压缩包，先打包到 /opt/kylinlist-retired-YYYYMMDD.tar.gz 并确认 G 盘备份仍在）：\n        sudo rm -rf /opt/kylinlist\n        rm -rf ~/Documents/GitHub/kylinlist-deploy\n   c) G 盘上的 kylinlist-deploy/、两个 kylinlist-deploy-backup-* 目录与 8180 切换前\n      移出的 /etc/nginx/retired-kylinlist/kylinlist.conf 备份是否保留由用户决定；\n      建议至少保留到 KylinMemo 真机验收完成后。\n\n服务端镜像升级：只复制新 images 和本次变更的 Compose/nginx 配置，
保留生产 data/public、data/stats、data/branding、data/logs 与 .env.prod；
导入新 tar，修改 .env.prod 的镜像版本后 up -d。不需要重新投递客户端安装包。

----------------------------------------
三、显式回滚与恢复
----------------------------------------

自动 watch 是“一次性消费”，不是永远追随 incoming 最高版本。
已成功消费的版本在回滚后不会被自动升回。

  cd /opt/kylinmemo
  docker compose --env-file .env.prod -f docker-compose-prod.yml run --rm publisher status
  docker compose --env-file .env.prod -f docker-compose-prod.yml run --rm publisher rollback --to 1.3.1

手工 publish 仍作为故障恢复命令保留，但不是日常流程。publish/rollback/watch
共用 data/.publisher.lock，避免并发破坏 stable 或 history。

回滚更新通道不会回滚客户端程序或统计数据。镜像回滚则保留旧 tar，
将 .env.prod 指回旧镜像版本后 up -d。历史安装包目录不要手工删除。
新栈的回滚目标只存在于新数据根；更名前旧版本的回滚仍在旧栈上操作。

----------------------------------------
四、统计、品牌与日志
----------------------------------------

  GET  /api/v1/stats/summary       聚合统计，不返回 IP 明细
  POST /api/v1/stats/usage         客户端每小时聚合上报，body 最大 8KiB
  /s/                              管理页，无鉴权，仅限可信内网管理员

客户端“使用统计”窗口只显示本机累计数据，不含全局统计、下载量与上报状态。
网站品牌覆盖在 data/branding/site/，编辑 config.json 和 Logo 后刷新生效，
无需重建镜像；客户端、开始菜单和桌面入口的品牌覆盖见源码 docs/branding.md。

下载量来自 nginx 实际 GET/200 安装包日志，按 request_id 去重。日志轮转：

  bash rotate-logs.sh

脚本先触发统计导入，再轮转并通知 nginx，90 天后清理旧日志。
所有业务持久化都在 data/ 的宿主目录中；升级时不要盲目覆盖生产 data。

常用维护：

  docker compose --env-file .env.prod -f docker-compose-prod.yml ps
  docker compose --env-file .env.prod -f docker-compose-prod.yml logs -f http stats publisher
  docker compose --env-file .env.prod -f docker-compose-prod.yml down

tar、.env.prod、incoming、public、stats、日志、品牌素材与校验文件均不入 Git。
真实生产宿主和麒麟/飞腾真机验收由用户完成，不能以开发机演练替代。

----------------------------------------
五、目录结构与备份
----------------------------------------

生产目录（示例 /opt/kylinmemo/，内容即复制后的本目录）：

  docker-compose-prod.yml  编排；所有持久化都是 ./data 下的宿主 bind mount
  .env.prod                端口与镜像版本（不入 Git）
  host_nginx.conf          宿主 nginx 反代配置
  images/                  服务端镜像 tar 与 SHA256SUMS（可由源码重新生成）
  data/                    全部运行数据，备份重点：
    incoming/              待发布与已消费的 CI release（回滚需要）
    public/                对外 v2 清单与历史安装包
    stats/                 统计 SQLite
    branding/site/         网站品牌覆盖
    logs/                  nginx 访问/下载日志
  tests/                   发布工具回归测试，仅开发机使用

备份：在低写入窗口内整体打包 data/ 与 .env.prod，即可完整恢复业务状态。
镜像 tar 与 incoming 都可由 CI release 重新生成，但历史 incoming 建议保留，
因为显式回滚依赖其中的安装包。本目录之外没有需要单独备份的运行数据；
旧栈 /opt/kylinlist/ 的备份仍按旧栈自己的说明进行。
