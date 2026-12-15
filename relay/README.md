# IssueTrace Relay

Relay 是独立的团队事件箱。它提供团队 Web、JSON API 和 CLI，同一个事件可以由多位成员接力处理。每次状态变更和进展跟随事件写入 SQLite，记录操作者、服务时间与版本。个人 Desk 工作区继续保存在个人设备上。

运行包内请打开 `docs/user-manual.md`，也可阅读[在线用户手册](https://github.com/MengdlMole/IssueTrace/blob/main/docs/user-manual.md)。新团队可直接使用包内 `examples/init_team.py` 生成首次配置。

## 选择运行包

从 [GitHub Releases](https://github.com/MengdlMole/IssueTrace/releases) 选择 Relay 版本。以下以 `1.0.0` 为例。服务只需在团队选定的主机上运行一份，成员通过浏览器访问。每个 Relay 实例对应一个团队。

若版本仍处于草稿阶段，请由有仓库写权限的维护者下载并分发归档及对应的 `.sha256` 文件。

| 服务主机 | 归档 | 运行依赖 |
|---|---|---|
| Windows 11 x64 | `IssueTrace-Relay-1.0.0-windows-x86_64.zip` | 系统 UCRT 和 CNG，包内已编译 SQLite |
| Ubuntu 24.04 x64 | `IssueTrace-Relay-1.0.0-linux-x86_64.tar.gz` | 系统 SQLite 与 OpenSSL 3 |
| Ubuntu 24.04 arm64 | `IssueTrace-Relay-1.0.0-linux-arm64.tar.gz` | 系统 SQLite 与 OpenSSL 3 |
| macOS Apple Silicon | `IssueTrace-Relay-1.0.0-macos-arm64.tar.gz` | 系统 SQLite 与 CommonCrypto |

启动服务和使用 Web 界面只需表中依赖。使用团队 CLI 时另准备 Python 3.8+。

## 准备配置文件

| 文件或目录 | 如何准备 | 用途 |
|---|---|---|
| `members.json` | 从包内 [`config.example.json`](config.example.json) 复制到数据目录，填入分组和成员令牌哈希 | 一次性初始化，成功后备份并移出运行目录 |
| `relay.sqlite3` | 首次启动时自动创建，预先创建其父目录 | 持久化团队事件、进展及接力历史 |
| `share/issuetrace-relay/` | 随运行包解压，启动时传入该目录 | Web 页面与静态资源 |
| `Caddyfile` | 按[团队 HTTPS](#团队-https)示例准备 | 多台机器通过同一 HTTPS 地址访问时使用 |
| `issuetrace-relay.service` | 按 [Linux 后台运行](#linux-后台运行)示例准备 | 需要 Linux 开机启动时使用 |

将数据目录放在解压目录之外，让 Relay 运行账号对数据目录有读写权限，对程序目录有读取和执行权限。SQLite 运行中还会在数据库旁创建 `-wal`、`-shm` 文件。升级时可直接切换到新程序目录。若现有包里缺少某个可选示例，可从上表链接下载到解压目录的 `examples/` 中，保留原文件名。

### members.json 示例

```json
{
  "groups": {
    "triage": "待分流",
    "payments": "支付与退款"
  },
  "members": [
    {
      "id": "relay-owner",
      "label": "Relay 管理负责人",
      "role": "super_admin",
      "tokenSha256": "<替换为超级管理员令牌的 SHA-256>"
    },
    {
      "id": "zhangsan",
      "label": "张三",
      "role": "admin",
      "tokenSha256": "<替换为张三令牌的 SHA-256>"
    },
    {
      "id": "lisi",
      "label": "李四",
      "tokenSha256": "<替换为李四令牌的 SHA-256>"
    },
    {
      "id": "team-assistant",
      "label": "团队助手",
      "automation": true,
      "tokenSha256": "<替换为团队助手令牌的 SHA-256>"
    }
  ]
}
```

填写全部占位值，使用 UTF-8 保存文件。

- `groups` 至少有一项。键用于 API 和 CLI，值用于列表、筛选和详情。旧配置的 `queues` 仍可读取，既有事件沿用原分组 ID。
- `members` 至少有一位人工成员。管理员设置 `"role": "admin"`，超级管理员设置 `"role": "super_admin"`，省略角色时默认为普通用户。分组和成员 ID 最长 64 个字符，首字符为英文字母或数字，其余可用英文字母、数字、`_`、`-`、`.`。成员显示名可用中文。
- 每位成员使用不同的令牌。配置文件存 64 位小写十六进制哈希，网页和 CLI 使用原始令牌。助手专用账号设置 `automation: true`。
- 第一次启动时，Relay 将配置写入 SQLite。验证管理员和超级管理员可以登录后，建议把 `members.json` 安全备份到运行目录之外，然后删除运行目录中的副本。后续启动从 SQLite 读取配置，启动命令中的配置路径仍可沿用。
- 从尚未支持一次性初始化的版本升级时，若数据库已有团队配置，首次启动只从文件补录超级管理员，现有成员、分组和标签来自数据库。想启用超级管理员的已有实例应在这次启动前准备好条目。
- 请安全保存超级管理员的原始令牌。配置文件保存的是哈希，管理页面无法重置超级管理员密钥。

在 Linux 或 macOS 中，为每位成员分别运行一次：

```sh
token="$(openssl rand -hex 32)"
printf '原始令牌 %s\n' "$token"
printf '%s' "$token" | openssl dgst -sha256 | awk '{print $NF}'
unset token
```

Windows PowerShell 可以用 .NET 自带的随机数和 SHA-256：

```powershell
$bytes = New-Object byte[] 32
$rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
try { $rng.GetBytes($bytes) } finally { $rng.Dispose() }
$token = [BitConverter]::ToString($bytes).Replace('-', '').ToLowerInvariant()
$sha256 = [System.Security.Cryptography.SHA256]::Create()
try { $hash = [BitConverter]::ToString($sha256.ComputeHash([Text.Encoding]::ASCII.GetBytes($token))).Replace('-', '').ToLowerInvariant() } finally { $sha256.Dispose() }
Write-Output "原始令牌 $token"
Write-Output "配置哈希 $hash"
Remove-Variable token, hash, bytes
```

将原始令牌通过私密渠道交给对应成员。为团队助手接入 CLI 时，将原始令牌保存在助手的密钥配置中。

## 分平台启动

以下命令均假设运行包及其同名 `.sha256` 文件已下载到当前目录。通过 Actions 的 Artifacts 下载时，先解开 GitHub 外层下载文件。每个示例使用全新解压目录。首次启动前编辑生成的 `members.json`，将其中的占位值替换成实际哈希。

### Windows 11 x64

打开 PowerShell，校验、解压并创建数据目录：

```powershell
$archive = 'IssueTrace-Relay-1.0.0-windows-x86_64.zip'
$expected = ((Get-Content -LiteralPath "$archive.sha256" -Raw).Trim() -split '\s+')[0]
$actual = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
if ($actual -ne $expected) { throw 'Relay SHA-256 不匹配' }
Expand-Archive -LiteralPath $archive -DestinationPath .

$app = (Resolve-Path '.\IssueTrace-Relay-1.0.0-windows-x86_64').Path
$data = Join-Path $env:LOCALAPPDATA 'IssueTrace\Relay'
New-Item -ItemType Directory -Path $data -Force | Out-Null
$members = Join-Path $data 'members.json'
if (-not (Test-Path -LiteralPath $members)) { Copy-Item -LiteralPath (Join-Path $app 'config.example.json') -Destination $members }
notepad.exe $members
```

保存配置后，在同一窗口运行：

```powershell
& (Join-Path $app 'bin\issuetrace-relay.exe') (Join-Path $data 'relay.sqlite3') $members (Join-Path $app 'share\issuetrace-relay') 8400
```

该窗口保持运行，按 Ctrl+C 停止。在另一窗口用 `Invoke-RestMethod http://127.0.0.1:8400/health` 检查。部署到常开主机时，可在任务计划程序中设为登录时启动，使用同一账号、程序绝对路径和上面四个启动参数。参数有空格时分别用双引号括起。

### Ubuntu 24.04

用 `uname -m` 查看架构，按运行包表选 `x86_64` 或 `arm64`。安装缺少的运行库：

```sh
sudo apt-get update
sudo apt-get install libsqlite3-0 libssl3t64
```

按主机架构自动选择归档：

```sh
case "$(uname -m)" in
    x86_64) archive=IssueTrace-Relay-1.0.0-linux-x86_64.tar.gz ;;
    aarch64|arm64) archive=IssueTrace-Relay-1.0.0-linux-arm64.tar.gz ;;
    *) printf '当前架构没有对应的 Relay 包\n' >&2; exit 1 ;;
esac
sha256sum -c "$archive.sha256" && tar -xzf "$archive"
app="$PWD/${archive%.tar.gz}"
data="$HOME/.local/share/issuetrace-relay"
umask 077
mkdir -p "$data"
test -f "$data/members.json" || cp "$app/config.example.json" "$data/members.json"
chmod 600 "$data/members.json"
```

编辑 `$data/members.json`，保存后从当前终端启动：

```sh
"$app/bin/issuetrace-relay" "$data/relay.sqlite3" "$data/members.json" "$app/share/issuetrace-relay" 8400
```

用另一终端运行 `curl -fsS http://127.0.0.1:8400/health`。安装 `curl` 或使用浏览器即可检查该地址。

#### Linux 后台运行

团队服务可以使用 [`issuetrace-relay.service.example`](examples/issuetrace-relay.service.example)。示例以专用服务账号 `issuetrace-relay` 运行，使用程序目录 `/opt/issuetrace-relay/current` 和数据目录 `/var/lib/issuetrace-relay`。先创建账号及部署目录，保存成员配置并确保该账号可以读取配置和写入数据目录。已在终端启动 Relay 时先停止终端中的实例。将示例调整为实际路径后放到 `/etc/systemd/system/issuetrace-relay.service`。

首次安装时，可以用下列命令准备账号和目录。这里沿用上一节已经填好配置的 `$app` 和 `$data`。已有服务账号或部署目录时，使用其现有配置。

```sh
sudo useradd --system --user-group --home-dir /var/lib/issuetrace-relay --shell /usr/sbin/nologin issuetrace-relay
sudo install -d -o issuetrace-relay -g issuetrace-relay -m 0700 /var/lib/issuetrace-relay
sudo install -d -m 0755 /opt/issuetrace-relay
sudo cp -a "$app" /opt/issuetrace-relay/current
sudo install -o issuetrace-relay -g issuetrace-relay -m 0600 "$data/members.json" /var/lib/issuetrace-relay/members.json
sudo install -m 0644 "$app/examples/issuetrace-relay.service.example" /etc/systemd/system/issuetrace-relay.service
```

如果先做过本机试用并产生了需要保留的事件，停止试用实例后，按[备份、升级和排查](#备份升级和排查)将其数据库备份恢复到服务数据目录。

```sh
sudo systemctl daemon-reload
sudo systemctl enable --now issuetrace-relay.service
systemctl status issuetrace-relay.service
sudo journalctl -u issuetrace-relay.service -n 50 --no-pager
```

修改成员配置后执行 `sudo systemctl restart issuetrace-relay.service`。

### macOS Apple Silicon

用 `uname -m` 确认是 `arm64`。从终端执行：

```sh
archive=IssueTrace-Relay-1.0.0-macos-arm64.tar.gz
shasum -a 256 -c "$archive.sha256" && tar -xzf "$archive"
app="$PWD/${archive%.tar.gz}"
data="$HOME/Library/Application Support/IssueTrace Relay"
umask 077
mkdir -p "$data"
test -f "$data/members.json" || cp "$app/config.example.json" "$data/members.json"
chmod 600 "$data/members.json"
open -e "$data/members.json"
```

保存成员配置后，在原终端启动：

```sh
"$app/bin/issuetrace-relay" "$data/relay.sqlite3" "$data/members.json" "$app/share/issuetrace-relay" 8400
```

用另一终端执行 `curl -fsS http://127.0.0.1:8400/health`。需要登录后常驻时，可用 [`io.issuetrace.relay.plist.example`](examples/io.issuetrace.relay.plist.example) 配置 LaunchAgent。将其中的程序和数据路径替换为绝对路径，再保存到 `~/Library/LaunchAgents/io.issuetrace.relay.plist`。示例随当前用户登录启动，日志保存到数据目录。切换到 LaunchAgent 前先停止终端中的实例。

```sh
agent="$HOME/Library/LaunchAgents/io.issuetrace.relay.plist"
mkdir -p "$HOME/Library/LaunchAgents"
test -f "$agent" || cp "$app/examples/io.issuetrace.relay.plist.example" "$agent"
open -e "$agent"
```

保存绝对路径后运行：

```sh
plutil -lint "$agent"
launchctl bootstrap "gui/$(id -u)" "$agent"
launchctl print "gui/$(id -u)/io.issuetrace.relay"
```

修改配置后可执行 `launchctl kickstart -k "gui/$(id -u)/io.issuetrace.relay"`。要停止并卸载该用户的任务，执行 `launchctl bootout "gui/$(id -u)" "$agent"`。

### 登录验收

- `/health` 应返回 `"ok": true` 和当前程序版本。
- 在服务主机打开 `http://127.0.0.1:8400`，输入一位人工成员的原始令牌。
- 用一个测试事件验证提交、认领、进展、上传材料、接力和结案。浏览器刷新后应继续使用当前登录会话。

## 通过局域网 IP 访问

默认只监听服务主机的 `127.0.0.1`。在启动命令末尾加 `--listen IP` 可直连局域网网卡。将示例里的 IP 换成服务器的实际网卡地址，然后在另一台设备打开 `http://192.168.1.50:8400`。

```powershell
& (Join-Path $app 'bin\issuetrace-relay.exe') (Join-Path $data 'relay.sqlite3') $members (Join-Path $app 'share\issuetrace-relay') 8400 --listen 192.168.1.50
```

```sh
"$app/bin/issuetrace-relay" "$data/relay.sqlite3" "$data/members.json" "$app/share/issuetrace-relay" 8400 --listen 192.168.1.50
```

如果系统防火墙阻挡访问，需允许获准网段访问该 TCP 端口。`--listen 0.0.0.0` 会监听所有 IPv4 网卡。IPv6 地址直接传给参数，浏览器 URL 使用方括号。直连 HTTP 不加密访问密钥和材料，适用于可信内网。需要加密时使用下文的 HTTPS 反向代理。团队 CLI 通过内网 IP 使用 HTTP 时，加上 `--allow-http --url http://192.168.1.50:8400`。

## 团队 HTTPS

使用 HTTPS 时，Relay 可以沿用默认的 `127.0.0.1` 监听，在同一台主机运行 HTTPS 反向代理。以下是 [`Caddyfile.example`](examples/Caddyfile.example) 的内部域名示例：

```caddyfile
relay.team.internal {
    tls internal
    reverse_proxy 127.0.0.1:8400
}
```

将示例复制为 `Caddyfile`，将域名解析到服务主机，并让团队浏览器及 CLI 运行环境信任该 Caddy 实例的根证书。服务主机对获准网段开放代理 HTTPS 端口。Relay 和代理之间使用本机回环连接。如果 Relay 改用其他端口，同步更新 `reverse_proxy`。有组织签发的证书时可使用组织已有的 TLS 代理配置。[Caddy 反向代理](https://caddyserver.com/docs/quick-starts/reverse-proxy) · [Caddy 内部证书](https://caddyserver.com/docs/automatic-https#local-https)

```sh
caddy validate --config Caddyfile --adapter caddyfile
caddy run --config Caddyfile --adapter caddyfile
```

从另一台成员设备打开 `https://relay.team.internal/health`，再登录网页。CLI 使用相同的 HTTPS 基础地址。单机使用可以直接访问回环地址。

## 备份、升级和排查

1. 用 SQLite 客户端执行在线备份。初始化后的成员与团队配置随数据库备份保存。以下示例在数据目录运行，备份文件名使用新的名称。Windows 可单独准备 `sqlite3.exe`，在 PowerShell 中执行同样的命令。运行中直接复制数据库主文件会遗漏可能仍在 WAL 中的写入。[SQLite CLI](https://www.sqlite.org/cli.html)

   ```sh
   sqlite3 relay.sqlite3 ".backup relay-backup.sqlite3"
   sqlite3 relay-backup.sqlite3 "PRAGMA integrity_check;"
   ```

2. 升级时停止 Relay，将新版解压到另一个程序目录，改用新二进制和对应的 `share/issuetrace-relay`，继续使用原 SQLite 数据库。
3. 启动后检查 `/health`、成员登录和旧事件详情。恢复时先停机，使用备份数据库和相应版本的程序启动。若回退到旧版，请使用升级前的备份。

使用数据库结构 v4 的构建首次打开旧库时，会在事务内按历史操作生成 `event_current` 表，并建立筛选索引。请预留数据库和 WAL 增长的磁盘空间，等待服务启动完成。若历史操作的修订号不一致，升级会回滚并报告对应事件 ID。请保留原库及错误输出，先核对备份，避免手工修改历史或强行调整 `user_version`。

列表、报表和导出直接读取当前状态。事件详情仍从历史记录还原。每次提交、流转、分类或上传材料时，Relay 在同一事务内写入当前状态和历史。停留时长和跟催按查询时刻计算。不要在 Relay 运行期间直接修改底层数据表。

| 现象 | 检查项 |
|---|---|
| 启动提示成员配置无效 | JSON 是否为 UTF-8、占位值是否全部替换、ID 和令牌哈希是否有重复、是否至少保留一位人工成员 |
| 提示端口绑定失败 | 是否已有进程占用该本机端口。改端口时同步更新健康检查与代理 |
| 提示无法打开数据库 | 数据目录是否已创建，服务账号能否在数据库目录创建文件 |
| 网页提示 401 | 是否输入原始令牌，令牌轮换后服务是否重启 |
| 本机健康，其他设备访问失败 | 检查 DNS、代理 HTTPS 端口、代理目标、客户端 CA 信任 |

## 处理事件

- 用户提交标题、描述、分组和标签。分组是单个业务归口，标签可以选择多个。已认证成员可以查看团队事件。任一人工成员可认领没有定向邀请的待处理事件。
- 当前处理人记录进展、阶段实际耗时和下次更新时间。邀请其他成员接手后，原处理人继续负责，接手人接受时才结束原阶段。每个阶段保留开始时间、结束时间与实际耗时。
- 当前处理人填写结论后结案。详情页用流程图展示提交、认领、接力和结案，下方按时间展示处理记录。
- 最新进展和历史进展支持 Markdown 的列表、标题、引用、代码块、表格和链接。截图与日志可在详情页的「处理材料」上传。
- 列表支持按名称关键词、当前处理人、分组、完整标签、状态和跟催组合筛选。可选择提交、结束或最后更新时间来限定日期范围或排序。日期按浏览器当地时区计算，结束日期包含当天。按结束时间限定范围时只返回已结案事件。
- 待认领满 24 小时、当前处理阶段到达更新期限或处理中邀请逾期时会出现在跟催结果里。
- 助手可以查询已配置的分组、标签和成员，提交事件，并对自己提交的待处理事件发定向邀请。需要由人主动交给助手，助手接受后才有该阶段的进展、移交和结案权限。助手无法直接认领池中事件。

### 下载材料到本地处理

认领事件后，打开详情页，点击 **下载处理材料**。当前处理人可以下载，结案后由最后一位处理人下载。使用 Desk 时，选择 **工具 → 导入 Relay 事件…** 并打开原始 ZIP。再次导入新版会追加团队记录，个人笔记不会自动回传。使用 Obsidian 时，将 `IssueTrace-Relay-<事件ID>-r<修订号>.zip` 解压到本地工作目录，从 `event.md` 开始处理。

服务首次启动会在数据库中生成稳定的 `instanceId`，可通过已认证的 `GET /api/v1/capabilities` 查看。更换端口、移动数据库、备份恢复都保留该标识。克隆同一数据库的两个服务会被 Desk 视为同一来源，独立团队请分别初始化数据库。

当前处理人可在详情页的 **处理材料** 选择文件和类型后上传。单文件最多 20 MiB，单事件最多 100 个文件且合计最多 60 MiB。上传会生成一条事件记录并更新修订号。同一团队的成员可以在详情页查看和单独下载材料，接力后材料仍随事件保留。文件与事件一起保存在 SQLite。新版会升级数据库结构，回退旧版时请恢复升级前的数据库备份。

材料包使用 UTF-8 文本和固定相对路径，根目录包含以下内容。

| 文件或目录 | 内容 |
|---|---|
| `manifest.json` | 格式标识 `issuetrace.relay-material`、版本 `1`、实例 ID、事件 ID、修订号、分组和人员 ID 及名称、状态、标签、描述、最新进展、结论、时间和文件映射 |
| `event.md` | 事件信息、描述、最新进展、结论，以及可供本地编辑的「本地补充」章节 |
| `timeline.md` | 按发生顺序排列的接力阶段、各阶段耗时和操作记录 |
| `attachment/` | 已上传的截图和普通附件，可继续在本地补充 |
| `logs/` | 已上传的日志、调用链和排查输出，可继续在本地补充 |

清单中的时间使用 Unix 秒，未结案的 `completedAt` 为 `null`。Markdown 中使用 UTC 时间。文件间使用相对路径引用。清单中的 `attachments` 记录文件 ID、原始文件名、上传者和归档路径，归档文件名以材料 ID 加前缀，保留同名文件。归档文件名中的修订号标明下载时的事件快照。本地新增的进展、材料或结论，可在 Relay 详情页按需提交。

## 团队管理

管理员和超级管理员使用各自的访问令牌登录后，可以打开页眉的 **团队管理**。超级管理员只能通过一次性配置载入，成员列表和团队管理页面都不会展示该账号。超级管理员可管理团队和修改事件分类，分类历史统一显示「系统」。日常提交、认领、接力和上传材料请使用普通团队账号。

事件列表和详情顶部均显示事件 ID，例如 `#42`。窄屏列表在事件标题旁显示编号，详情页的浏览器标签页标题也包含编号。使用 CLI 或 API 引用事件时传入数字部分，例如 `42`。

网页登录会话在同一站点的浏览器标签页之间共享。复制事件链接或点击列表的 **新标签页** 可直接访问。会话最长 12 小时，退出登录、重置成员令牌或重启 Relay 会让相应会话失效。

- **成员与密钥**。填写成员 ID、显示名和角色，Relay 生成访问密钥。复制后交给对应成员，原始密钥只在生成时展示。重置其他成员的密钥会立即让旧密钥失效。服务端只存密钥哈希。
- **分组**。可新增、改名、归档、恢复和删除。归档后仍可查看和筛选组内事件。删除前先将组内事件改到其他组，团队至少保留一个有效分组。
- **标签**。没有启用标签管理时可自由输入。管理员添加第一个标签后，提交时从候选标签中多选。删除标签将它移出候选列表，已有事件上的标签保留。
- **改组和改标签**。管理员可在事件详情打开「编辑分组和标签」，包括已结案事件。修改会记入时间线。

## AI 跟催接口

助手使用自己的令牌请求 `GET /api/v1/events?followup=1`，或运行 `issuetrace-relay-cli list --followup`。使用 `nextCursor` 或兼容字段 `nextBefore` 逐页获取全部结果。列表已带事件 ID、标题、分组、最新进展、处理人、状态、停留时间、最后更新时间和下一次更新时间 `nextCheckpointAt`。使用 `GET /api/v1/context` 解析分组和成员显示名。详情链接为 `<Relay 地址>/#/events/<事件 ID>`。

每个事件的 `followupActions` 提供机器可读的跟催原因、到期时间 `dueAt`、逾期秒数 `overdueSeconds` 和成员 ID `recipient`。

| 原因 | 汇总或推送对象 |
|---|---|
| `unclaimed` | `recipient` 为 `null`，列入对应分组的待分流汇总 |
| `checkpoint` | 当前处理人 |
| `handoff` | 仍对事件负责的当前处理人，`offer.recipient` 提供受邀人的 ID |

助手可以用成员 ID 关联团队通讯录，按人合并跟催内容并调用团队消息渠道。Relay 提供跟催数据，成员联系方式和实际推送由团队助手管理。

## CLI

团队事件可通过现有 IP/端口 API 提交、检索、汇总和导出。CLI 的 `report` 与 `export` 支持时间、分组、标签等组合条件，以及 JSON 和 CSV 输出。本发行包包含独立的 Relay MCP 和操作 Skill。[Relay AI 接入与完整示例](docs/ai-integration.md)

先设置 `ISSUETRACE_RELAY_TOKEN`。配置 `ISSUETRACE_RELAY_URL` 可连接团队 HTTPS 地址。默认地址是 `http://127.0.0.1:8400`。URL 填写基础地址，命令会自动追加 API 路径。命令输出 JSON。每次编辑先读当前 `revision`。遇到 HTTP 409 时重新读取事件再决定下一步。

在 Linux 或 macOS 的包目录中运行下列命令：

```sh
export ISSUETRACE_RELAY_URL='https://relay.team.internal'
printf '请输入 Relay 原始令牌后回车\n'
read -r -s ISSUETRACE_RELAY_TOKEN
export ISSUETRACE_RELAY_TOKEN
./bin/issuetrace-relay-cli context
./bin/issuetrace-relay-cli submit --title "退款回调超时" --group payments --tag 回调
./bin/issuetrace-relay-cli list --followup
```

在 Windows 的包目录中，用 PowerShell 7.1+ 执行下列命令。已安装 Python 但缺少 `py` 启动器时用 `python` 运行同一脚本。[PowerShell 令牌输入参数](https://learn.microsoft.com/en-us/powershell/module/microsoft.powershell.utility/read-host#-maskinput)

```powershell
$env:ISSUETRACE_RELAY_URL = 'https://relay.team.internal'
$env:ISSUETRACE_RELAY_TOKEN = Read-Host 'Relay 原始令牌' -MaskInput
py -3 .\bin\issuetrace-relay-cli context
py -3 .\bin\issuetrace-relay-cli submit --title '退款回调超时' --group payments --tag 回调
py -3 .\bin\issuetrace-relay-cli list --followup
```

例如新建事件返回 ID `42` 且当前 `revision` 为 `0`。人工成员可用 `act` 认领，并通过标准输入传入操作 JSON。其他操作采用相同方式。先查看实际 ID 和最新版本。

```sh
./bin/issuetrace-relay-cli show 42
printf '%s' '{"type":"claim","revision":0,"checkpointMinutes":120}' | ./bin/issuetrace-relay-cli act 42
```

PowerShell 中的等效操作：

```powershell
py -3 .\bin\issuetrace-relay-cli show 42
@{ type = 'claim'; revision = 0; checkpointMinutes = 120 } | ConvertTo-Json -Compress | py -3 .\bin\issuetrace-relay-cli act 42
```

用完 CLI 后，在 Linux 或 macOS 运行 `unset ISSUETRACE_RELAY_TOKEN`，在 PowerShell 运行 `Remove-Item Env:ISSUETRACE_RELAY_TOKEN`。

API 的成员、分组与标签查询是 `GET /api/v1/context`。事件列表、创建和详情使用 `GET/POST /api/v1/events` 与 `GET /api/v1/events/{id}`。处理操作使用 `POST /api/v1/events/{id}/actions`，传入 `type` 与当前 `revision`。列表返回 `nextBefore` 时可用 `?before=...` 加载下一页。旧客户端仍可提交 `queue`，旧版 CLI 参数 `--queue` 仍可使用。

Desk 通过 `GET /api/v1/capabilities` 的 `inboxViews` 判断收件箱支持情况。`GET /api/v1/events?inbox=available` 列出可公开认领的事件，`inbox=incoming` 列出邀请当前认证成员接手的事件。筛选在分页前执行，仅用于列表。未认领事件的邀请过期后回到公共池。已有处理人的移交逾期仍可接受，接手前责任人不变。

Desk 确认后向 `POST /api/v1/events/{id}/actions` 发送 `type`（`claim` 或 `accept`）、`revision`、`instanceId` 和 `checkpointMinutes`（1 至 43200 分钟）。提交成功后按新版本取回材料。收到 409 时先刷新，核对当前处理人和版本。

列表查询还支持 `q`、`owner`、`tag`、`group`、`status`、`followup=1`、`sort=created|updated|completed` 和 `order=asc|desc`。`dateField` 使用相同的三个时间字段，范围 `from`（含）和 `until`（不含）使用 Unix 秒。若返回 `nextCursor`，保持其他参数一致并传入 `cursor` 获取下一页。处理材料可通过 `GET /api/v1/events/{id}/material` 下载。

当前处理人也可从新版 Desk 的 **工具 → 回传到 Relay… → 在线回传…** 直接预览提交。在线和离线提交使用同一接口，在线模式会在成功后自动请求最新材料。

当 `GET /api/v1/capabilities` 返回 `deskReturn.receipts=true` 时，在线回传可以携带 `Idempotency-Key`（1 到 128 个可见 ASCII 字符）。此时 POST 返回精简回执，包含事件 ID、版本、状态、处理人、提交人 `submittedBy` 和操作 `operation`，移交另带接手人。未带键的旧客户端继续收到完整事件详情。回传键按提交人隔离，与创建事件的键分开。相同事件、原始请求字节和键可取得首次成功回执，换事件或更改内容复用同一键会返回 409。

响应中断时，Desk 用原键请求一次 `GET /api/v1/events/{id}/desk-return/receipt`，只核对结果，不重复提交。查不到本人对应回执时返回 404，此时原请求可能还在处理中。请先核对事件历史。关闭窗口或退出后不会在后台继续查询。

在线移交、结案需要 `GET /api/v1/capabilities` 的 `deskReturn.onlineActionsV2` 声明对应操作。仍使用 `POST /api/v1/events/{id}/desk-return` 和下文的二进制格式。版本 2 的文件头使用 `text` 替代 `progress`，只用于在线操作。以下示例省略附件字节。

```json
{"schema":"issuetrace.desk-return","version":2,"instanceId":"0123456789abcdef0123456789abcdef","eventId":12,"revision":3,"operation":"propose","recipient":"bob","offerMinutes":1440,"text":"已排查网关，请检查回调","minutes":35,"attachments":[]}
```

移交须指定有效接手人和 1 至 43200 分钟的跟催期限。交接说明写入进展，接手前原处理人继续负责。结案使用 `operation=complete`，省略 `recipient` 与 `offerMinutes`，`text` 为结论。以回执版本为准，不能假设一次操作只增加一个版本。正文、工时、附件及最终操作在一个事务内提交，失败全部回滚。

网页的 **Desk 回传** 仅向当前处理人展示。打开事件详情，选择可信的 `.itr` 文件，核对预览后提交。选择文件时只在浏览器中读取内容，提交后进展、可选的当前环节总分钟数、每份附件分别生成流水记录，同一事务提交。团队事件变化后需重新下载材料、导入 Desk 并重新生成回传文件。

`POST /api/v1/events/{id}/desk-return` 使用 `application/octet-stream`，正文为原始文件。首行是 UTF-8 JSON（最多 65536 字节，LF 结尾），随后按清单顺序拼接文件原始字节，合计最多 10 MiB。无附件示例为

```json
{"schema":"issuetrace.desk-return","version":1,"instanceId":"0123456789abcdef0123456789abcdef","eventId":12,"revision":3,"progress":"已复现","minutes":35,"attachments":[]}
```

附件项形如 `{"name":"trace.log","kind":"log","size":128}`，类型为 `log` 或 `attachment`。进展必填，最多 16 KiB。省略 `minutes` 保留原工时。成功返回最新详情。403 表示无处理权限，409 表示实例、事件或版本不符。超时后先查询详情，勿擅自修改版本重发。

材料上传使用 `POST /api/v1/events/{id}/attachments?kind=attachment&name=<URL 编码的文件名>`，正文为原始字节，`Content-Type` 为 `application/octet-stream`。日志用 `kind=log`。返回更新后的事件详情。按文件下载使用 `GET /api/v1/events/{id}/attachments/{fileId}`。管理员编辑事件分类使用 `POST /api/v1/events/{id}/classification`，JSON 字段为 `revision`、`group` 和 `tags`。

| 操作 | 所需额外字段 |
|---|---|
| `claim`、`accept`、`checkpoint` | `checkpointMinutes` |
| `propose` | `recipient`、`offerMinutes` |
| `cancelOffer` | 无 |
| `progress`、`complete` | `text` |
| `effort` | `minutes` |
| `return` | `group` |

## 构建和打包

创建草稿可在 GitHub Actions 选择 **IssueTrace release drafts**，分支选 `main`，产品选 `relay` 或 `both`。单独手动运行 Relay packages and release 仅打包。

源码构建需要 CMake 3.24+ 和 C++20。Linux 同时需要 SQLite 和 OpenSSL 3 开发库。Windows 使用 MSYS2 UCRT64 的 MinGW-w64，CMake 下载并校验固定的 SQLite 源码。macOS 使用系统 SDK。HTTP 和 JSON 依赖由 CMake 下载并校验固定版本。Relay 代码采用 GPL-3.0-or-later。运行包附带 cpp-httplib、nlohmann/json 和 Markdown 浏览器组件的开源许可。Markdown 使用随包分发的 [markdown-it 15.0.3](https://www.npmjs.com/package/markdown-it/v/15.0.3)。

```sh
cmake -S relay -B build/relay -DCMAKE_BUILD_TYPE=Release
cmake --build build/relay --parallel
ctest --test-dir build/relay --output-on-failure
bash relay/package.sh build/relay
```

本地运行包和校验文件位于 `build/relay/artifacts/`。Windows 下从 UCRT64 终端执行构建与打包命令。GitHub 的 **Relay packages and release** 针对 Windows x64、Linux x64/arm64 和 macOS arm64 运行构建、测试与解包冒烟。单独推送与 Relay CMake 版本相符的 `relay-v*` 标签后，工作流创建 Relay 预发布草稿。

当前使用自托管令牌和单团队实例。组织 SSO、分组级访问权限、Desk 双向联动，以及基于知识库的 AI 语义分流仍待接入。
