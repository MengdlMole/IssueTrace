# IssueTrace 用户使用手册

适用版本为 Desk 3.1.0 和 Relay 1.0.0。两个程序独立安装、独立升级。只记录个人事件，下载 Desk 即可。只处理团队事件，管理员部署一份 Relay，其他人用浏览器即可。需要保留个人排查笔记再选择性回传时，同时使用两者。

| 要做的事 | 从哪里开始 |
|---|---|
| 第一次运行、迁移旧数据 | [安装与工作区](#install) |
| 记事件、计时、提醒、整理材料 | [个人处理](#desk) |
| 查找、统计、导出和恢复 | [管理与复盘](#review) |
| 部署团队服务、设置管理员 | [服务初始化](#setup) |
| 接单、接力、跟催和结案 | [团队处理](#relay) |
| 把团队材料带到本机再回传 | [Desk 与 Relay 协作](#bridge) |
| 用终端或 AI 操作 | [命令行](#cli) · [API 与 AI](#ai) |
| 备份、更新、故障定位 | [运维与排查](#ops) |

每段命令从对应产品的解压根目录开始。Windows 示例使用 PowerShell 7.1+，macOS 和 Linux 使用 Bash。每一行是一条完整命令，按顺序执行，同一小节保留终端窗口。显示自动折行不影响复制。带示例日期、服务器地址和事件编号的命令，请换成自己的值。初次演练使用独立目录和测试事件。

<a id="install"></a>
## 1. 选择安装包和工作区

从 [GitHub Releases](https://github.com/MengdlMole/IssueTrace/releases) 下载对应平台的压缩包和同名的 `.sha256`。草稿仅对有权限的维护者可见。通过 Actions 下载时先解开外层归档。`-dev` 表示开发包，版本号本身不证明已签名或通过正式验收。

| 平台 | Desk 便携包 | Relay 服务包 |
|---|---|---|
| Windows 11 x64 | `IssueTrace-3.1.0-windows-x86_64-dev.zip` | `IssueTrace-Relay-1.0.0-windows-x86_64.zip` |
| macOS Apple Silicon | `IssueTrace-3.1.0-macos-arm64-dev.zip` | `IssueTrace-Relay-1.0.0-macos-arm64.tar.gz` |
| Linux x64 | `IssueTrace-3.1.0-linux-x86_64-dev.tar.gz` | `IssueTrace-Relay-1.0.0-linux-x86_64.tar.gz` |
| Linux ARM64 | `IssueTrace-3.1.0-linux-arm64-dev.tar.gz` | `IssueTrace-Relay-1.0.0-linux-arm64.tar.gz` |

在下载目录校验文件。以下以 Desk 为例，校验 Relay 时替换文件名。校验失败请停止解压，重新获取匹配版本的压缩包和摘要。

Windows

```powershell
$archive = 'IssueTrace-3.1.0-windows-x86_64-dev.zip'
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne ((Get-Content "$archive.sha256" -Raw).Trim() -split '\s+')[0]) { throw 'SHA-256 不一致' }
Expand-Archive -LiteralPath $archive -DestinationPath .
```

macOS

```bash
shasum -a 256 -c IssueTrace-3.1.0-macos-arm64-dev.zip.sha256
ditto -x -k IssueTrace-3.1.0-macos-arm64-dev.zip .
```

Linux x64，ARM64 用户把文件名中的 `x86_64` 换成 `arm64`。

```bash
sha256sum -c IssueTrace-3.1.0-linux-x86_64-dev.tar.gz.sha256
tar -xzf IssueTrace-3.1.0-linux-x86_64-dev.tar.gz
```

保留整个解压目录，Windows 双击 `IssueTrace.exe`，macOS 打开 `IssueTrace.app`。Linux 在解压后的根目录执行启动脚本。

```bash
./IssueTrace
```

首次启动默认使用文档目录下的 `IssueTraceWorkspace`。在 **工具 → 切换工作区** 选择独立的可写目录。已有工作区请先备份，再选择包含 `issuetrace.db` 的整个目录。若是空白界面，先核对路径。数据库、附件、备份和导出目录应放在程序目录外。不要把运行中的 SQLite 文件放进多人同时写入的同步盘。

<a id="desk"></a>
## 2. 从收到反馈到完成处理

### 2.1 三分钟演练

1. 按 **Ctrl+N**，macOS 使用 **⌘N**。输入「退款成功后订单仍显示处理中」，提出人填「张三 111」。可先保存，稍后补充。
2. 打开 **更多信息/编辑**，输入事件描述并粘贴截图。优先级选高，分组填「支付/退款」，标签填「回调,线上」，服务填「订单」，补充处理人、版本和跟踪单，点击 **保存**。历史值可从下拉框复用。
3. 进入 **事件记录**，选中该事件，改为 **处理中** 并开始计时。输入「查网关日志，退款回调返回 200」，按 **Ctrl+Enter** 保存普通记录。macOS 对应使用 ⌘。
4. 输入「已确认回调到达，正在核对订单写入」，按 **Ctrl+Shift+Enter** 保存进展。它会出现在事件进展和列表摘要中。
5. 等待对方补充信息时暂停计时，改为 **等待**，设置自定义提醒。回到事件后继续计时。状态和计时是两项操作，离开前核对计时指示。
6. 选择 **结论** 记录「补偿任务已重跑，订单状态已恢复」，在详情中补充结论和验证结果，暂停计时并标记完成。检查解决时间。个人完成不会自动关闭 Relay 事件。

### 2.2 记录、草稿和附件

| 操作 | 结果与注意事项 |
|---|---|
| 普通记录 | 适合 SQL、日志、排查思路和暂时猜测。时间线按发生时间倒序展示。 |
| 进展 | 适合已核实的阶段结果和下一步。记录错类型时点该条的编辑，修改类型、正文或发生时间后保存。 |
| 结论 | 用于根因、解决和验证。导出之前也要检查事件表单中的结论字段。 |
| 长文本 | 可滚动、单条折叠、复制和打开链接。编辑状态可用 Ctrl/⌘+Enter 保存。点击日期可收起当天。 |
| 截图与文件 | 在输入框粘贴截图，或拖入图片、日志和其他附件。核对待导入清单后确认。图片和文字可以共存。 |
| 文本附件 | 在记录的更多菜单中把长日志粘贴为文本附件。可重命名显示名或复制绝对路径。真实文件名由 Desk 管理。 |
| 暂存 | 快速记录可暂存关闭。回到原工作区继续填写。草稿尚未成为正式记录，退出前确认重要内容已保存。 |

不要移动工作区内的单个附件。路径用于本机定位，发给团队请改用回传或归档。粘贴日志前检查密钥、个人信息及业务数据。

### 2.3 计时与提醒

**累计处理时间**统计实际投入。点击开始和暂停生成时间段，继续计时会在已有累计值上增加。手动调整累计值后，到计时明细核对最后的时间段。需要修正跨日记录时直接编辑每段起止时间，避免重叠。计时明细允许新增和删除时间段。

**停留时间**表示事件在某个状态或处理人处经过的时间，包括等待。提醒用于避免事件长期没有进展。工作台的「需要关注」用于查看到期和长时间未更新的事件，「全部事件」中仍可找到它们。需要系统通知时保持应用运行，并检查操作系统的通知权限。

<a id="review"></a>
## 3. 查找、统计、复盘

- **事件管理**　左侧选择分组，按层级展开。拖到另一分组内会连同子分组移动，拖到行间可调整顺序。点击卡片上的标签增加或取消筛选，换组前留意仍生效的筛选条件。
- **事件结论**　卡片显示详情中已保存的结论，长内容缩为一行。在「更多筛选」中选择「有结论」或「无结论」，可与分组、状态等组合并保存为视图。只有空白或仅在时间线添加结论记录的事件，仍归入「无结论」。
- **检索**　按 Ctrl/⌘+F，尝试输入 `退款 "回调超时"`。可以限定标题、时间线、附件名或事件 ID，再叠加处理人、状态、服务、版本、优先级、日期和工时范围。附件只检索文件名。可保存常用筛选或设为当前工作区的默认视图。
- **快速查看**　展开卡片查看用时和最近五条摘要，选择「只看进展」聚焦阶段结果。点写进展可直接进入编辑区。连续筛选时等待「检索中」消失后再核对结果。
- **时间线**　默认显示最新 100 条。点击「加载更早记录」继续。类型和关键词筛选覆盖全部历史，每次载入 100 条匹配记录。清空筛选回到原来的浏览范围。
- **事件日历**　按创建日回顾新增事件，或切到从创建至完成的区间视图。打开耗时大盘，按选定日期、周、月、年或自定义区间看事件、分组和标签分布。按标签看耗时时，多个标签平分该事件的耗时。按标签汇总事件数量时，同一事件可进入多个标签统计。
- **HTML 报告**　在事件管理中先筛选并排序，点击事件列表上方的「导出报告」。概要版包含标题、跟踪单、处理人、分组、标签、服务、版本、状态、优先级、时间、累计工时及是否填写结论。可选加入最新进展和事件结论正文。不包含描述、其他时间线记录、图片和附件。请使用新的文件名。
- **查看和分享**　用浏览器打开单个 HTML 文件即可离线使用。可组合筛选、排序、展开事件或打印全部匹配行的概要。日期范围包含首尾两天，按导出端本地时间计算，工时为事件截至导出时的累计值。报告不会自动更新。浏览器内筛选只改变显示，分享前务必在 Desk 中限定导出范围并检查敏感信息。
- **导出**　在工具中设置默认导出目录。Markdown 适合放入 Obsidian 库，XLSX 适合汇总和分发。导出的时间线按正序排列。归档前检查日志和截图是否含隐私。

Markdown 导出目录以创建时间 `YYYYMMDDHH` 加空格开头。事件记录保存详细过程，事件总结用于补充关键操作、定位、解决、验证和遗留问题。总结中的相关附件应自行挑选。再次导出会更新生成内容，保留已有总结和额外文件。请在总结中维护手写复盘，导出目录中的编辑不会反向同步到 Desk。

误删时进入 **回收站**，选中事件或记录恢复。永久删除需再次确认，成功后只能依靠历史备份恢复。正在被其他程序占用的附件可能在下次打开工作区时才清理。

<a id="setup"></a>
## 4. 管理员部署 Relay

### 4.1 创建一个新团队

一支团队启动一份 Relay。完整解压运行包，进入包含 `bin`、`share`、`examples` 的目录。数据库放在程序目录之外。以下演练在相邻目录 `relay-data` 创建数据，升级时继续指向原目录。若已有数据库，跳过初始化，先阅读第 9 节。

服务和网页本身不需要 Python。随包的初始化助手和团队 CLI 使用 Python 3.8 或更高版本。首次运行以下命令会生成两个独立的随机令牌。请在私人终端运行，马上把两枚原始令牌分开存到密码管理器，不要转发终端截图。脚本遇到已有数据库或配置会停止。

Windows PowerShell

```powershell
py -3 .\examples\init_team.py ..\relay-data
```

macOS 和 Linux

```bash
python3 examples/init_team.py ../relay-data
```

- `relay-owner` 是超级管理员，专用于管理，普通成员和管理员看不到它，无法在管理页重置其令牌。
- `admin` 是日常管理员，可以管理人员、分类，也能处理事件。先用此身份做演练。
- 默认有「待分流」和「支付与退款」两个分组。可在首次启动前编辑 `members.json`。新增人员和轮换令牌通常在启动后的团队管理页完成。

### 4.2 手工准备配置

用过上面的脚本可跳过此节。手动部署时复制包内 `config.example.json` 为数据目录中的 `members.json`，使用 UTF-8 保存。下面展示字段结构，必须将示例中的哈希说明换成真实的 64 位小写十六进制 SHA-256。页面登录使用原始令牌。每位成员使用独立的随机令牌，计算哈希时不要加换行。

```json
{
  "groups": {"triage": "待分流", "payments": "支付与退款"},
  "tags": ["回调", "线上"],
  "members": [
    {"id": "relay-owner", "label": "负责人", "role": "super_admin", "tokenSha256": "替换为超级管理员令牌哈希"},
    {"id": "admin", "label": "值班管理员", "role": "admin", "tokenSha256": "替换为管理员令牌哈希"},
    {"id": "alice", "label": "张三 111", "role": "user", "tokenSha256": "替换为成员令牌哈希"},
    {"id": "assistant", "label": "团队助手", "automation": true, "tokenSha256": "替换为助手令牌哈希"}
  ]
}
```

成员与分组 ID 最长 64 个字符，以英文字母或数字开头，其余允许英文字母、数字、下划线、连字符和点。显示名可以包含中文和空格。至少保留一个可用分组和一个人工成员。助手不能兼任管理员。省略 `tags` 表示允许自由填写，设置列表后以可用标签为准。

### 4.3 启动、检查和停止

Windows PowerShell

```powershell
.\bin\issuetrace-relay.exe ..\relay-data\relay.sqlite3 ..\relay-data\members.json .\share\issuetrace-relay 8400
```

macOS 和 Linux

```bash
./bin/issuetrace-relay ../relay-data/relay.sqlite3 ../relay-data/members.json ./share/issuetrace-relay 8400
```

保持终端运行。浏览器访问 [健康检查](http://127.0.0.1:8400/health)，确认 `ok` 为真且版本正确。打开 [团队事件列表](http://127.0.0.1:8400)，用 `admin` 的原始令牌登录。另开浏览器私密窗口验证超级管理员。按 Ctrl+C 停止前台服务。

**首次初始化成功后，成员、令牌哈希和分类保存在数据库中。** 将配置安全备份到其他位置后，移除运行目录中的 `members.json`。再次启动仍保留命令中的配置路径参数。修改同名文件不会更新已初始化的团队。若重启后要求重新配置，先核对工作目录和数据库路径，避免创建一个空团队。

### 4.4 团队访问

默认仅本机可访问。需要局域网直连时先停止原进程，将下面的 `192.168.1.50` 换成服务器实际网卡地址。只在可信的隔离网络中测试明文 HTTP。正式部署优先让 Relay 监听回环地址，通过受信任的 HTTPS 反向代理提供服务。

Windows PowerShell

```powershell
.\bin\issuetrace-relay.exe ..\relay-data\relay.sqlite3 ..\relay-data\members.json .\share\issuetrace-relay 8400 --listen 192.168.1.50
```

macOS 和 Linux

```bash
./bin/issuetrace-relay ../relay-data/relay.sqlite3 ../relay-data/members.json ./share/issuetrace-relay 8400 --listen 192.168.1.50
```

成员访问 `http://192.168.1.50:8400`。绑定指定网卡后，健康检查也用该地址。其他电脑上的 `127.0.0.1` 指向它们自己。后台常驻可使用 Windows 任务计划程序、Linux systemd 或 macOS launchd。参考 Relay 包内 README 和 examples，将程序、数据库、配置、网页目录改为绝对路径。

<a id="relay"></a>
## 5. 从团队入池到结案

### 5.1 管理成员和分类

管理员登录后打开 **团队管理**，创建成员 ID 和显示名，按角色分配密钥。通过私密渠道交付给本人。密钥遗失时轮换并重新登录，更新所有使用该密钥的客户端。每个助手使用独立的自动化身份。不要把超级管理员令牌交给助手。

分组代表归口，一个事件只选一个。标签代表多个特征，如「线上」「回调」。管理员可以在事件详情纠正分类，也能维护分组及标签。调整前先筛选相关事件，保留至少一个有效分组。网页显示名称，命令行传分组 ID。

### 5.2 两人接力示例

| 环节 | 如何操作 | 如何核对 |
|---|---|---|
| 提交 | 提交「退款回调超时」，写明环境、复现时间和现象，选择支付与退款分组 | 列表出现团队编号，例如 `#42`。记录此编号。 |
| 认领 | 张三打开详情，认领并约定下次更新时间 | 处理人变为张三，详情出现首个处理阶段。 |
| 排查 | 写 Markdown 进展，说明已查证内容和下一步，上传脱敏日志 | 详情的阶段流水出现记录。单文件最多 20 MiB，每个事件最多 100 个文件且合计最多 60 MiB。 |
| 移交 | 张三选择李四，写明交接依据，设置接手期限 | 李四接受前仍由张三负责。邀请超时需要跟催。 |
| 接手 | 李四先查看历史，再接受移交并设下次更新时间 | 张三的阶段结束，李四的阶段开始。此前进展仍能看到。 |
| 结案 | 李四记录修复、验证结果、遗留风险并提交结论 | 事件显示完成时间，最终阶段关闭。 |

团队列表可按标题、处理人、分组、标签、状态、跟催条件及时间范围筛选。日期字段可选提交、更新、结束，按结束时间查询只包含已完成事件。网页日期使用浏览器当地时间，结束日包含当天。详情的停留时长和填写的实际工时含义不同。

待认领满 24 小时、超过下次更新期限、处理中移交邀请超时会进入跟催结果。值班人员先看当前环节有无新进展，再决定联系谁。服务返回待跟催事件，消息汇总和发送需由团队助手或人工执行。

<a id="bridge"></a>
## 6. 在 Desk 里处理 Relay 事件

### 6.1 在线领取与更新

1. 在 Desk 点 **团队待办** 或 **工具 → Relay 收件箱**。填写服务根地址和自己的原始令牌，不附加 API 路径。需要重复使用时勾选「本次运行复用连接」。共享电脑用完请断开。
2. 在「待认领」选择公共事件，或在「待我接手」打开定向邀请。点 **团队记录** 查看详情，核对进展和材料后再认领或接受。仅查看不会改变归属。
3. 接手后自动导入。若领取成功但下载失败，从「我处理中」重新导入，不要重复认领。已关联的事件用 **更新材料** 追加新版本。若本地事件在回收站，先恢复。
4. 在本地记录日志、代码和临时推断。团队事件号与 Desk 本地 ID 分开使用。团队待办按事件去重，注意未读、即将到期、待更新和有草稿标记。复用连接时后台约每 5 分钟检查一次，不会自动提交。

### 6.2 选择性回传

打开关联事件的 **回传到 Relay**，选择更新进展、移交或结案。从时间线挑选可共享内容，检查附件和当前阶段工时，点 **在线回传 → 预览**。只提交明确确认的内容。

- 工时填写**当前处理阶段累计分钟数**。原来 20 分钟，再投入 15 分钟应填 35。留空保持原值，填 0 清零。
- 附件默认不选，Desk 回传合计最多 10 MiB。确认文件内部已脱敏。团队成员可能看到已提交材料。
- 移交要核对接手人 ID 和邀请期限。结案需要额外确认。团队结案不会替你暂停本地计时或修改个人状态。
- 如果网络中断，先检查团队记录与回执。已成功但未下载到新版本时点「核对并更新材料」。出现版本冲突时刷新并重新预览。

### 6.3 离线交接与 Obsidian

当前处理人在 Relay 详情下载处理材料，结案后由最后一位处理人下载。Desk 通过 **工具 → 导入 Relay 事件** 选择原始 ZIP。需要在 Obsidian 查阅时另解压一份，从 `event.md` 开始。保留材料包中的相对路径，不修改清单或重新压缩后再导入。

网络不通时，Desk 可将进展和选定材料另存为 `.itr`。到 Relay 对应事件中选择回传文件，预览后确认。该文件只用于更新进展。生成文件本身不会更新团队事件。移交和结案使用在线回传或网页。

<a id="cli"></a>
## 7. 命令行操作

### 7.1 Desk 本地创建、追加和汇总

下面创建一个独立演练工作区。日常使用时将 `../desk-demo` 换成 Desk 中正在使用的工作区路径。已有工作区可以跳过 `init`。路径有空格时保留引号。

Windows PowerShell

```powershell
.\issuetrace-cli.exe --version
.\issuetrace-cli.exe local init --workspace ../desk-demo
$created = .\issuetrace-cli.exe local create --workspace ../desk-demo --title '退款回调超时' --reporter '张三 111' --group '支付/退款' --tag '回调' --service gateway --priority high | ConvertFrom-Json
$id = $created.event.id
.\issuetrace-cli.exe local record --workspace ../desk-demo --event $id --type progress --text '已核对网关日志'
.\issuetrace-cli.exe local show --workspace ../desk-demo --event $id --include-content
.\issuetrace-cli.exe local list --workspace ../desk-demo --group '支付' --tag '回调'
.\issuetrace-cli.exe local report --workspace ../desk-demo --by group --output ../group-summary.xlsx
.\issuetrace-cli.exe local export-table --workspace ../desk-demo --tag '回调' --output ../events.xlsx
New-Item -ItemType Directory -Force ../archives
.\issuetrace-cli.exe local export --workspace ../desk-demo --group '支付' --output ../archives
```

macOS 和 Linux。示例用 Python 3 读取创建结果中的本地 ID。

```bash
./bin/issuetrace-cli --version
./bin/issuetrace-cli local init --workspace ../desk-demo
id=$(./bin/issuetrace-cli local create --workspace ../desk-demo --title '退款回调超时' --reporter '张三 111' --group '支付/退款' --tag '回调' --service gateway --priority high | python3 -c 'import json,sys; print(json.load(sys.stdin)["event"]["id"])')
./bin/issuetrace-cli local record --workspace ../desk-demo --event "$id" --type progress --text '已核对网关日志'
./bin/issuetrace-cli local show --workspace ../desk-demo --event "$id" --include-content
./bin/issuetrace-cli local list --workspace ../desk-demo --group '支付' --tag '回调'
./bin/issuetrace-cli local report --workspace ../desk-demo --by group --output ../group-summary.xlsx
./bin/issuetrace-cli local export-table --workspace ../desk-demo --tag '回调' --output ../events.xlsx
mkdir -p ../archives
./bin/issuetrace-cli local export --workspace ../desk-demo --group '支付' --output ../archives
```

`record` 接受 `note`、`progress`、`conclusion`。`show` 默认省略正文。`export` 批量导出事件材料，`export-table` 每个事件一行，`report` 按维度汇总。重复演练请换用新的输出路径。

用 `export-html` 生成离线报告，可复用 `--group`、`--tag`、`--query`（标题）、`--owner`、`--status` 和日期条件。默认仅导出概要，添加 `--include-content` 可包含最新进展和结论正文。

```powershell
.\issuetrace-cli.exe local export-html --workspace ../desk-demo --group "支付" --output ../events.html
```

```bash
./bin/issuetrace-cli local export-html --workspace ../desk-demo --group "支付" --include-content --output ../events.html
```

按时间汇总的例子如下。`--date-field` 可选 `created`、`updated`、`completed`。CLI 日期按 UTC，包含起点，不包含终点。`--by` 可选 `day`、`month`、`group`、`tag`、`status`。Windows 把可执行文件换为 `.\issuetrace-cli.exe`。

```bash
./bin/issuetrace-cli local report --workspace ../desk-demo --date-field updated --from 2026-12-01 --until 2027-01-01 --by tag --output ../december.xlsx
```

已有日志时可单独追加材料。下面的 `gateway.log` 需事先放在程序目录的上一级。`archive` 默认包含完整时间线，使用 `--entry` 指定要归档的记录 ID，或用 `--overview-only` 只归档概览。

```bash
./bin/issuetrace-cli local import --workspace ../desk-demo --event "$id" --type note --text '脱敏日志' --file ../gateway.log
./bin/issuetrace-cli local archive --workspace ../desk-demo --event "$id" --output ../archives
```

### 7.2 Relay 团队命令

在另一个终端进入 Relay 解压根目录。演练使用日常管理员的令牌，实际团队请用个人令牌。默认连接本机 8400。访问远端时设置 `ISSUETRACE_RELAY_URL` 为团队 HTTPS 根地址。在隔离局域网使用 HTTP 数字 IP 时需在子命令前显式增加 `--allow-http`。

Windows PowerShell

```powershell
$env:ISSUETRACE_RELAY_URL = 'http://127.0.0.1:8400'
$env:ISSUETRACE_RELAY_TOKEN = Read-Host 'Relay 成员令牌' -MaskInput
py -3 .\bin\issuetrace-relay-cli context
py -3 .\bin\issuetrace-relay-cli submit --title '退款回调超时' --group payments --tag '回调'
py -3 .\bin\issuetrace-relay-cli list --group payments
py -3 .\bin\issuetrace-relay-cli list --followup
py -3 .\bin\issuetrace-relay-cli report --by group --format csv --output ../relay-report.csv
py -3 .\bin\issuetrace-relay-cli export --group payments --format csv --output ../relay-events.csv
```

macOS 和 Linux，在 Bash 中执行。输入令牌后按回车，屏幕不回显。

```bash
export ISSUETRACE_RELAY_URL='http://127.0.0.1:8400'
read -r -s -p 'Relay 成员令牌 ' ISSUETRACE_RELAY_TOKEN
export ISSUETRACE_RELAY_TOKEN
python3 bin/issuetrace-relay-cli context
python3 bin/issuetrace-relay-cli submit --title '退款回调超时' --group payments --tag '回调'
python3 bin/issuetrace-relay-cli list --group payments
python3 bin/issuetrace-relay-cli list --followup
python3 bin/issuetrace-relay-cli report --by group --format csv --output ../relay-report.csv
python3 bin/issuetrace-relay-cli export --group payments --format csv --output ../relay-events.csv
```

下面只在演练团队操作。假设刚创建的事件为 `42`，先看详情。确认仍待认领且 `revision` 为 0 后再执行第二条。真实编号和版本以服务器结果为准。认领会改变责任人。材料下载后可在 Desk 导入。Windows 使用 `py -3 .\bin\issuetrace-relay-cli` 调用同一工具。

```bash
python3 bin/issuetrace-relay-cli show 42
printf '%s' '{"type":"claim","revision":0,"checkpointMinutes":120}' | python3 bin/issuetrace-relay-cli act 42
python3 bin/issuetrace-relay-cli material 42 --output ../relay-42.zip
```

回到 Desk 程序目录，使用导入响应的 `eventId`，不要把团队编号直接传给个人命令。这里假设已把 ZIP 放到 Desk 程序目录的上一级。

```bash
local_id=$(./bin/issuetrace-cli local import-relay --workspace ../desk-demo --file ../relay-42.zip | python3 -c 'import json,sys; print(json.load(sys.stdin)["eventId"])')
./bin/issuetrace-cli local prepare-return --workspace ../desk-demo --event "$local_id" --text '已核对网关日志，下一步排查队列' --output ../progress.itr
```

用完后关闭终端，或在 Bash 执行 `unset ISSUETRACE_RELAY_TOKEN`，在 PowerShell 执行 `Remove-Item Env:ISSUETRACE_RELAY_TOKEN`。

<a id="ai"></a>
## 8. API、MCP 和 AI 助手

### 8.1 开启 Desk 本机 API

Desk 桌面应用无需常驻。单独启动 CLI 服务，保持终端运行。默认仅在本机提供只读接口，按 Ctrl+C 停止。使用第 7 节创建的演练工作区。以下命令生成新令牌并存入当前终端的环境变量。

Windows PowerShell

```powershell
$env:ISSUETRACE_DESK_TOKEN = py -3 -c "import secrets; print(secrets.token_hex(32))"
.\issuetrace-cli.exe local serve --workspace ../desk-demo --port 8410
```

macOS 和 Linux

```bash
export ISSUETRACE_DESK_TOKEN="$(openssl rand -hex 32)"
./bin/issuetrace-cli local serve --workspace ../desk-demo --port 8410
```

如需接入独立 AI 客户端，在启动服务前把同一枚令牌安全配置给客户端。新终端不会自动继承上一窗口的变量。也可先用密码管理器生成令牌，在两个进程分别注入相同值。用带有 `Authorization: Bearer` 认证头的请求检查能力。以下命令在已设置相应令牌的另一个 Bash 终端执行。

```bash
curl -fsS -H "Authorization: Bearer $ISSUETRACE_DESK_TOKEN" http://127.0.0.1:8410/api/v1/capabilities
curl -fsS -H "Authorization: Bearer $ISSUETRACE_RELAY_TOKEN" http://127.0.0.1:8400/api/v1/capabilities
```

允许创建和追加记录时，先停止原进程，复用原令牌，按需启用写入开关。

```bash
./bin/issuetrace-cli local serve --workspace ../desk-demo --port 8410 --allow-create --allow-record
```

```powershell
.\issuetrace-cli.exe local serve --workspace ../desk-demo --port 8410 --allow-create --allow-record
```

### 8.2 让 AI 客户端连接

需要 MCP 时准备 Python 3.10+，在所选虚拟环境安装依赖。仅使用桌面界面、浏览器和原生 Desk CLI 时可跳过。

```bash
python3 -m venv .venv
.venv/bin/python -m pip install 'mcp>=1.12,<2'
```

```powershell
py -3 -m venv .venv
.\.venv\Scripts\python.exe -m pip install 'mcp>=1.12,<2'
```

在 AI 客户端分别注册两个 stdio 服务。命令填对应虚拟环境 Python 的绝对路径，参数填脚本绝对路径。凭据填入客户端的私密环境变量，不要提交到仓库。

| 设置 | Desk | Relay |
|---|---|---|
| 服务名称 | `issuetrace-desk` | `issuetrace-relay` |
| 脚本 | `integrations/issue_trace_mcp.py` | `integrations/issuetrace_relay_mcp.py` |
| 地址 | `ISSUETRACE_DESK_URL` | `ISSUETRACE_RELAY_URL` |
| 令牌 | `ISSUETRACE_DESK_TOKEN` | `ISSUETRACE_RELAY_TOKEN` |
| 可选创建权限 | `ISSUETRACE_DESK_ALLOW_CREATE=1` | `ISSUETRACE_RELAY_ALLOW_CREATE=1` |
| 可选追加权限 | `ISSUETRACE_DESK_ALLOW_RECORD=1` | 团队操作由成员身份、当前环节和具体接口决定 |
| Skill 文件 | `skills/issuetrace-desk/SKILL.md` | `skills/issuetrace-relay/SKILL.md` |

Desk 写入需要服务端与 MCP 同时启用。Relay 助手使用独立自动化账号。重启 MCP 后先让助手调用 `get_capabilities`，核对产品、账号和权限。Skill 用于指导操作，不会自动授权或启动服务。详细接口、参数和草稿格式见各产品包内的 `docs/ai-integration.md`。

### 8.3 可直接使用的工作指令

- **个人日报**　「查询今天更新的本地事件。按分组列出进展、待确认事项和下一步。不读取无关附件，不修改数据。」
- **团队分派**　「读取 Relay 的成员、分组和标签，结合团队职责表建议接手人并列出依据。没有明确归属时放入待分流，等我确认后提交。」自动化成员不能直接抢领公共池事件。只有收到邀请并接受后才能处理对应阶段。
- **跟催**　「读取所有到期事件并翻完分页。按当前处理人整理阶段起始时间、当前阶段最新进展、到期原因和建议话术，先给我预览。」跟催名单和工时由程序计算，助手负责归纳。上个阶段的进展不能替代当前处理人的进展。
- **交接与结案**　在 Desk 回传窗口选取记录，点「复制 AI 指令」。把助手返回的完整 JSON 粘贴到「预览 AI 草稿」，核对待确认项，再点「追加草稿正文」。确认无误后由处理人预览提交。

<a id="ops"></a>
## 9. 备份、升级与故障排查

### 9.1 Desk

1. 在工具菜单创建完整备份，将备份另存到程序目录和工作区之外。确认备份包含数据库和附件。
2. 下载对应系统及架构的完整更新包，校验摘要。通过工具菜单选择压缩包，等待自动重启。不要在更新时手动删除程序目录或 `.previous`。
3. 重新打开后检查版本、最近事件、附件和计时。启动健康检查失败时，更新器会尝试恢复旧程序。检查程序目录旁的 `IssueTrace-update.log`。
4. 手动迁移时先关闭旧 Desk、CLI 服务和所有使用工作区的进程，将完整工作区复制到独立目录。用新的解压包打开这份副本。确认可用前保留原工作区与旧版本。
5. 恢复备份也需先停止其他写入。若报告恢复中断，保留回滚目录和原始备份，按错误提示核对。不要让旧程序强行打开更新后的数据库。

### 9.2 Relay

先通知团队暂停提交，停止旧服务。备份整个数据目录，包括 `relay.sqlite3` 和存在的同名 WAL、SHM 文件，保留旧程序及初始化配置的离线备份。使用新目录解压新包，启动命令改用原数据库的绝对路径以及新版的网页目录。不要再次初始化团队。

启动后访问健康检查，验证管理员和成员登录、旧事件、操作历史、材料下载及团队连接。回退时停止服务，恢复升级前的完整数据副本和对应旧程序。复制同一数据库会保留团队实例 ID，独立团队应分别初始化。

### 9.3 常见问题

| 现象 | 优先检查 |
|---|---|
| Desk 看不到旧事件 | 确认当前工作区、清空筛选、检查回收站。不要新建同名数据库覆盖旧目录。 |
| 团队待办为空 | 对照服务地址、成员身份和当前视图，检查是否分页未完成或已结案。 |
| 401 或 403 | 确认使用原始令牌、没有混用两个产品的密钥，核对当前处理人和角色。 |
| 409 或提交结果未知 | 重新读取事件版本、当前处理人和流水。核对成功记录后再决定是否重试。 |
| 局域网访问不通 | 核对服务绑定地址、端口、主机防火墙和代理。浏览器使用服务主机地址。 |
| 旧团队无法新增超级管理员 | 超级管理员只在初始化阶段配置。已完成初始化后，修改 JSON 不会重建或覆盖成员。 |
| 本地 API 可读但不能写 | 核对服务启动参数和 MCP 写入开关，重新启动对应进程。 |
| Windows 升级提示文件被占用 | 关闭其他 Desk、CLI、预览和同步程序，确认目标目录可写，保留备份和更新日志后再重试。 |
| Obsidian 未显示附件 | 核对导出路径、库的忽略规则及相对链接。不要删除导出目录里的 `.issuetrace.json`。 |
