# IssueTrace Relay

Relay 是独立的团队事件箱。它提供团队 Web、JSON API 和 CLI，同一个事件可以由多位成员接力处理。每次状态变更和进展跟随事件写入 SQLite，记录操作者、服务时间与版本。个人 Desk 工作区继续保存在个人设备上。

## 选择运行包

从 [GitHub Releases](https://github.com/MengdlMole/IssueTrace/releases) 选择 Relay 版本。以下以 `0.3.0` 为例。服务只需在团队选定的主机上运行一份，成员通过浏览器访问。每个 Relay 实例对应一个团队。

若版本仍处于草稿阶段，请由有仓库写权限的维护者下载并分发归档及对应的 `.sha256` 文件。

| 服务主机 | 归档 | 运行依赖 |
|---|---|---|
| Windows 11 x64 | `IssueTrace-Relay-0.3.0-windows-x86_64.zip` | 系统 UCRT 和 CNG，包内已编译 SQLite |
| Ubuntu 24.04 x64 | `IssueTrace-Relay-0.3.0-linux-x86_64.tar.gz` | 系统 SQLite 与 OpenSSL 3 |
| Ubuntu 24.04 arm64 | `IssueTrace-Relay-0.3.0-linux-arm64.tar.gz` | 系统 SQLite 与 OpenSSL 3 |
| macOS Apple Silicon | `IssueTrace-Relay-0.3.0-macos-arm64.tar.gz` | 系统 SQLite 与 CommonCrypto |

启动服务和使用 Web 界面只需表中依赖。使用团队 CLI 时另准备 Python 3.8+。

## 准备配置文件

| 文件或目录 | 如何准备 | 用途 |
|---|---|---|
| `members.json` | 从包内 [`config.example.json`](config.example.json) 复制到数据目录，填入分组和成员令牌哈希 | 初始化团队配置 |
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
- `members` 至少有一位人工成员。给首位管理员添加 `"role": "admin"`，省略角色时默认为普通用户。已有部署可先停服务，修改 `members.json`，再用新版启动。分组和成员 ID 各自唯一，最长 64 个字符，首字符为英文字母或数字，其余可用英文字母、数字、`_`、`-`、`.`。成员显示名可用中文。
- 每位成员使用不同的令牌。配置文件存 64 位小写十六进制哈希，网页和 CLI 使用原始令牌。助手专用账号设置 `automation: true`。
- 首次在管理页保存后，Relay 从 SQLite 读取团队配置。成员、分组和标签的 Web 修改立即生效，备份和恢复时包含该 SQLite 数据库。升级前应备份数据库，回退到旧版时恢复升级前的备份。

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
try {
    $hash = [BitConverter]::ToString(
        $sha256.ComputeHash([Text.Encoding]::ASCII.GetBytes($token))
    ).Replace('-', '').ToLowerInvariant()
} finally { $sha256.Dispose() }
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
$archive = 'IssueTrace-Relay-0.3.0-windows-x86_64.zip'
$expected = ((Get-Content -LiteralPath "$archive.sha256" -Raw).Trim() -split '\s+')[0]
$actual = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
if ($actual -ne $expected) { throw 'Relay SHA-256 不匹配' }
Expand-Archive -LiteralPath $archive -DestinationPath .

$app = (Resolve-Path '.\IssueTrace-Relay-0.3.0-windows-x86_64').Path
$data = Join-Path $env:LOCALAPPDATA 'IssueTrace\Relay'
New-Item -ItemType Directory -Path $data -Force | Out-Null
$members = Join-Path $data 'members.json'
if (-not (Test-Path -LiteralPath $members)) {
    Copy-Item -LiteralPath (Join-Path $app 'config.example.json') -Destination $members
}
notepad.exe $members
```

保存配置后，在同一窗口运行：

```powershell
& (Join-Path $app 'bin\issuetrace-relay.exe') `
    (Join-Path $data 'relay.sqlite3') $members `
    (Join-Path $app 'share\issuetrace-relay') 8400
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
    x86_64) archive=IssueTrace-Relay-0.3.0-linux-x86_64.tar.gz ;;
    aarch64|arm64) archive=IssueTrace-Relay-0.3.0-linux-arm64.tar.gz ;;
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
"$app/bin/issuetrace-relay" "$data/relay.sqlite3" \
  "$data/members.json" "$app/share/issuetrace-relay" 8400
```

用另一终端运行 `curl -fsS http://127.0.0.1:8400/health`。安装 `curl` 或使用浏览器即可检查该地址。

#### Linux 后台运行

团队服务可以使用 [`issuetrace-relay.service.example`](examples/issuetrace-relay.service.example)。示例以专用服务账号 `issuetrace-relay` 运行，使用程序目录 `/opt/issuetrace-relay/current` 和数据目录 `/var/lib/issuetrace-relay`。先创建账号及部署目录，保存成员配置并确保该账号可以读取配置和写入数据目录。已在终端启动 Relay 时先停止终端中的实例。将示例调整为实际路径后放到 `/etc/systemd/system/issuetrace-relay.service`。

首次安装时，可以用下列命令准备账号和目录。这里沿用上一节已经填好配置的 `$app` 和 `$data`。已有服务账号或部署目录时，使用其现有配置。

```sh
sudo useradd --system --user-group --home-dir /var/lib/issuetrace-relay \
  --shell /usr/sbin/nologin issuetrace-relay
sudo install -d -o issuetrace-relay -g issuetrace-relay -m 0700 /var/lib/issuetrace-relay
sudo install -d -m 0755 /opt/issuetrace-relay
sudo cp -a "$app" /opt/issuetrace-relay/current
sudo install -o issuetrace-relay -g issuetrace-relay -m 0600 \
  "$data/members.json" /var/lib/issuetrace-relay/members.json
sudo install -m 0644 "$app/examples/issuetrace-relay.service.example" \
  /etc/systemd/system/issuetrace-relay.service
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
archive=IssueTrace-Relay-0.3.0-macos-arm64.tar.gz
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
"$app/bin/issuetrace-relay" "$data/relay.sqlite3" \
  "$data/members.json" "$app/share/issuetrace-relay" 8400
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
- 用一个测试事件验证提交、认领、进展、接力和结案。浏览器刷新后重新输入令牌。

## 团队 HTTPS

Relay 固定监听 `127.0.0.1`。团队成员从其他设备访问时，在同一台主机运行 HTTPS 反向代理，并使用团队可解析的域名。以下是 [`Caddyfile.example`](examples/Caddyfile.example) 的内部域名示例：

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

1. 用 SQLite 客户端执行在线备份，并复制同一时期的 `members.json`。以下示例在数据目录运行，备份文件名使用新的名称。Windows 可单独准备 `sqlite3.exe`，在 PowerShell 中执行同样的命令。运行中直接复制数据库主文件会遗漏可能仍在 WAL 中的写入。[SQLite CLI](https://www.sqlite.org/cli.html)

   ```sh
   sqlite3 relay.sqlite3 ".backup relay-backup.sqlite3"
   sqlite3 relay-backup.sqlite3 "PRAGMA integrity_check;"
   ```

2. 升级时停止 Relay，将新版解压到另一个程序目录，改用新二进制和对应的 `share/issuetrace-relay`。数据库和成员配置继续使用原数据目录。
3. 启动后检查 `/health`、成员登录和旧事件详情。恢复时先停机，将备份数据库和成员配置复制到干净的数据目录，再用一致的路径启动。保留旧程序包和备份，以便必要时按对应版本恢复。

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
- 列表支持按名称关键词、当前处理人、分组、完整标签、状态和跟催组合筛选。可选择提交、结束或最后更新时间来限定日期范围或排序。日期按浏览器当地时区计算，结束日期包含当天。按结束时间限定范围时只返回已结案事件。
- 待认领满 24 小时、当前处理阶段到达更新期限或处理中邀请逾期时会出现在跟催结果里。
- 助手可以查询已配置的分组、标签和成员，提交事件，并对自己提交的待处理事件发定向邀请。需要由人主动交给助手，助手接受后才有该阶段的进展、移交和结案权限。助手无法直接认领池中事件。

### 下载材料到本地处理

认领事件后，打开详情页，点击 **下载处理材料**。当前处理人可以下载，结案后由最后一位处理人下载。将 `IssueTrace-Relay-<事件ID>-r<修订号>.zip` 解压到本地工作目录，从 `event.md` 开始处理。在 Obsidian 中直接打开 Markdown，也可以在 Desk 中新建本地事件，再用材料导入入口添加这两个 Markdown 文件。

材料包使用 UTF-8 文本和固定相对路径，根目录包含以下内容。

| 文件或目录 | 内容 |
|---|---|
| `manifest.json` | 格式标识 `issuetrace.relay-material`、格式版本 `1`、Relay 事件 ID、修订号、分组和人员 ID、状态、标签、时间和文件映射 |
| `event.md` | 事件信息、描述、最新进展、结论，以及可供本地编辑的「本地补充」章节 |
| `timeline.md` | 按发生顺序排列的接力阶段、各阶段耗时和操作记录 |
| `attachment/` | 本地补充的截图和普通附件 |
| `logs/` | 本地补充的日志、调用链和排查输出 |

清单中的时间使用 Unix 秒，未结案的 `completedAt` 为 `null`。Markdown 中使用 UTC 时间。文件间使用相对路径引用，例如 `![排查截图](attachment/screenshot.png)` 和 `[网关日志](logs/gateway.log)`。归档文件名中的修订号标明下载时的事件快照。Relay 当前保存文本记录，下载时两个材料目录为空。本地新增的进展或结论，可在 Relay 详情页按需提交。

## 团队管理

首次开通时，停止 Relay，在启动参数所指向的 `members.json` 中给现有人工成员添加 `"role": "admin"`，保留原 `tokenSha256`。重启后用该成员原来的访问令牌登录，点击页眉的 **团队管理**。若团队已经通过管理页保存过配置，请由现有管理员新增管理员账号并分配密钥，当前角色从 SQLite 读取。

网页登录会话在同一站点的浏览器标签页之间共享。复制事件链接或点击列表的 **新标签页** 可直接访问。会话最长 12 小时，退出登录、重置成员令牌或重启 Relay 会让相应会话失效。

- **成员与密钥**。填写成员 ID、显示名和角色，Relay 生成访问密钥。复制后交给对应成员，原始密钥只在生成时展示。重置其他成员的密钥会立即让旧密钥失效。服务端只存密钥哈希。
- **分组**。可新增、改名、归档和恢复分组。归档后仍可查看和筛选历史事件，新事件和退回待认领时只可选择有效分组。至少保留一个有效分组。
- **标签**。现有实例默认允许自由输入标签。管理员添加第一个标签后，新事件可从受管标签中多选。停用标签后，历史事件上的标签保留。

## CLI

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
printf '%s' '{"type":"claim","revision":0,"checkpointMinutes":120}' |
  ./bin/issuetrace-relay-cli act 42
```

PowerShell 中的等效操作：

```powershell
py -3 .\bin\issuetrace-relay-cli show 42
@{ type = 'claim'; revision = 0; checkpointMinutes = 120 } |
    ConvertTo-Json -Compress | py -3 .\bin\issuetrace-relay-cli act 42
```

用完 CLI 后，在 Linux 或 macOS 运行 `unset ISSUETRACE_RELAY_TOKEN`，在 PowerShell 运行 `Remove-Item Env:ISSUETRACE_RELAY_TOKEN`。

API 的成员、分组与标签查询是 `GET /api/v1/context`。事件列表、创建和详情使用 `GET/POST /api/v1/events` 与 `GET /api/v1/events/{id}`。处理操作使用 `POST /api/v1/events/{id}/actions`，传入 `type` 与当前 `revision`。列表返回 `nextBefore` 时可用 `?before=...` 加载下一页。旧客户端仍可提交 `queue`，旧版 CLI 参数 `--queue` 仍可使用。

列表查询还支持 `q`、`owner`、`tag`、`group`、`status`、`followup=1`、`sort=created|updated|completed` 和 `order=asc|desc`。`dateField` 使用相同的三个时间字段，范围 `from`（含）和 `until`（不含）使用 Unix 秒。若返回 `nextCursor`，保持其他参数一致并传入 `cursor` 获取下一页。处理材料可通过 `GET /api/v1/events/{id}/material` 下载。

| 操作 | 所需额外字段 |
|---|---|
| `claim`、`accept`、`checkpoint` | `checkpointMinutes` |
| `propose` | `recipient`、`offerMinutes` |
| `cancelOffer` | 无 |
| `progress`、`complete` | `text` |
| `effort` | `minutes` |
| `return` | `group` |

## 构建和打包

源码构建需要 CMake 3.24+ 和 C++20。Linux 同时需要 SQLite 和 OpenSSL 3 开发库。Windows 使用 MSYS2 UCRT64 的 MinGW-w64，CMake 下载并校验固定的 SQLite 源码。macOS 使用系统 SDK。HTTP 和 JSON 依赖由 CMake 下载并校验固定版本。Relay 代码采用 GPL-3.0-or-later，cpp-httplib 和 nlohmann/json 的 MIT 声明随包分发。

```sh
cmake -S relay -B build/relay -DCMAKE_BUILD_TYPE=Release
cmake --build build/relay --parallel
ctest --test-dir build/relay --output-on-failure
bash relay/package.sh build/relay
```

本地运行包和校验文件位于 `build/relay/artifacts/`。Windows 下从 UCRT64 终端执行构建与打包命令。GitHub 的 **Relay packages and release** 针对 Windows x64、Linux x64/arm64 和 macOS arm64 运行构建、测试与解包冒烟。单独推送与 Relay CMake 版本相符的 `relay-v*` 标签后，工作流创建 Relay 预发布草稿。

当前使用自托管令牌和单团队实例。组织 SSO、分组级访问权限、团队附件、Desk 双向联动，以及基于知识库的 AI 语义分流仍待接入。
