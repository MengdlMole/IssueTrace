# IssueTrace

> 个人快速记录，团队接力处理。

**IssueTrace Desk（个人工作台）**是当前可用的桌面端，面向需要排查数据、日志和代码的开发者，支持快速记录、追加排查过程、计时、停滞提醒，以及 Markdown 和 XLSX 导出。

Desk 可独立离线使用，无需账号或服务端。个人数据保存在本地 SQLite 工作区，Markdown 和 XLSX 可用于导出和回顾。

### 规划中的组件

- **IssueTrace Relay（团队事件箱）**是团队服务的正式名称，替代设计中的临时名称 Box，负责提交、分流、认领、接力、跟催和结案。
- **IssueTrace CLI** 的本地命令已在开发构建提供，使用 `issuetrace-cli local …`。团队命令随 Relay 交付。`issuetrace-cli` 可避免在不区分大小写的文件系统上与桌面程序名冲突。

当前提供 Desk、首批本地 CLI 命令和 Relay 0.4.1 服务预览。Relay 提供 Web、JSON API、团队 CLI 与 SQLite 持久化。[Relay 部署文档](relay/README.md)包含 Windows、Linux、macOS 的启动命令、成员配置和 HTTPS 示例。Desk 便携包与 Relay 服务包分别构建和发布。

Desk、Relay 和 CLI 统一遵循 [开源策略](docs/open-source-policy.md)。Relay 必须可用开源组件自托管。本地命令和核心团队流程无需闭源 AI、商业 SDK 或付费服务。

明确可验证的规则由程序执行，需要理解上下文或处理歧义的任务由 AI 辅助。详见 [程序化能力与 AI 能力](docs/architecture.md#程序化能力与-ai-能力)。

## 当前版本与定位

| 项目 | 当前值 |
|---|---|
| 应用版本 | `2.1.4`，由 `CMakeLists.txt` 的 `project(... VERSION ...)` 唯一定义 |
| 工作区 schema | `10`；打开旧 schema 前自动创建迁移快照，schema 10 将历史累计计时迁移为可统计的计时段，并拒绝打开未来 schema |
| 产品阶段 | 内部预览版，不是面向公众的稳定版本 |
| 数据模式 | 单用户、本地优先；SQLite 是唯一事实来源，不要求账号或网络 |
| 许可证 | `GPL-3.0-or-later`，运行时仅使用开源许可组件 |
| 目标系统 | macOS 13+ arm64、Windows 11 x86_64、Linux x86_64/arm64 |

当前关键主流程是：

```text
快速收下事件 → 随手追加排查记录和证据 → 状态/提醒/计时 → 检索回顾 → 导出
```

## 能力边界

### 已支持

| 领域 | 当前能力 |
|---|---|
| 快速创建 | `Ctrl/Cmd + N` 打开与详情编辑共用的表单；仅事件标题必填，时间自动生成；描述可同时包含文字和图片，并可选填提出人、处理人、版本号、服务、优先级、多级分组、多个标签和问题单 |
| 事件详情 | “创建时间”和“提出时间”合并为一个可修正的“事件时间”；字段宽度只由窗口和单双列布局决定，不受内容长度影响；双列字段等宽、标题和控件顶部对齐，单行控件统一高度；标题、描述、进展和结论使用固定高度并在框内自动换行或滚动；只有点击“保存”才提交，“取消”不写入；提出人、处理人、版本号、服务、分组可选择历史值、粘贴或输入新值 |
| 事件记录 | 普通记录、进展、结论三种类型；自动记录时间，界面按时间倒序显示全部进展，导出按时间正序排列；可编辑内容和记录时间；长记录可折叠为单行，上下操作栏都可编辑、保存或删除；非编辑状态可选择复制文字，并可点击 Markdown 链接；最新进展立即同步到列表和详情 |
| 时间线草稿与快捷键 | 按事件自动保存未提交的时间线输入；`Ctrl/Cmd + Enter` 提交，`Ctrl/Cmd + Shift + Enter` 记录进展；不影响事件详情的显式保存规则 |
| 图片与附件 | 已创建事件的描述支持粘贴、选择或拖放图片；时间线支持粘贴截图、拖放或多选任意日志/附件，单文件最大 100 MB；长文本可直接保存为 TXT 附件；附件展示名可独立修改，并可复制工作区内真实文件的绝对路径 |
| 状态 | 固定为待处理、处理中、等待、已完成；从其他状态进入完成时写入本次解决时间，重复点击完成不会改写；从完成切回其他状态会清空旧解决时间；状态变化立即同步到各页面 |
| 关注与提醒 | 待处理超过 30 分钟、处理中超过 60 分钟未活动会进入“需要关注”；支持 30 分钟、2 小时、明天此时或自定义未来时间提醒，并通过托盘发送桌面通知 |
| 处理计时 | 每次开始和暂停都会持久化为独立计时段；“计时明细”弹窗支持新增、修改和删除历史区间；暂停后也可直接修正累计时间，最近的暂停点会随差值调整，明细合计始终等于累计时间；完成事件会自动暂停 |
| 事件管理 | 左侧多级分组树，右侧事件结果；分组可折叠、同级排序或连同全部子分组拖入其他分组；空分组显示在“默认分组” |
| 检索筛选 | 全文搜索标题、描述、进展、标签、服务、版本和问题单；组合筛选状态、优先级、标签、服务、版本、问题单、分组和处理时长；条件可逐个移除或一键重置 |
| 排序 | 按最后修改时间、事件时间、优先级、事件名称或累计处理时间排序 |
| 记录页切换 | 左侧“需要关注/全部事件”区域可调整高度；支持标题、描述、进展和标签模糊搜索，以及优先级筛选和三种排序 |
| 事件日历与耗时大盘 | 月视图可在“按事件日”和“按处理区间”之间切换；耗时大盘默认统计所选日期，可切换本周、本月、本年、全部或自定义区间，并按事件、分组、标签查看占比 |
| 回收站 | 事件和时间线记录删除前必须二次确认，删除后可在“工具 → 回收站”恢复；永久删除需再次确认，并清理所属附件文件 |
| 导出 | 单个事件导出为带图片和附件链接的自包含 Markdown 目录，可保存默认导出位置并重复导出；当前管理筛选结果导出为 XLSX；总结文档提供事件概述、事件处理、事件解决、验证和遗留问题等章节 |
| 工作区 | 切换本地工作区、完整性验证、完整备份和恢复；数据库迁移前自动备份 |
| 便携运行与升级 | 完整压缩包解压即用；在应用内选择同平台、同架构且版本更高的完整压缩包，保存草稿后自动退出、替换并重启；失败时回滚并重新打开旧版；Windows 备份目录遇到短暂占用时自动重试，并以复制后校验作为降级路径；不依赖更新服务器 |

### 有限支持

| 能力 | 当前限制 |
|---|---|
| 快速创建附件 | 事件描述支持在创建前粘贴、选择和拖放图片；任意日志及其他附件仍需创建事件后添加到时间线 |
| 事件总结 | 导出时可以一键生成总结模板，但应用内没有独立的富文本总结编辑器；重复导出会覆盖同名的 IssueTrace 生成文件，因此对 `事件总结.md` 的人工修改应另存或在最终导出后进行 |
| Markdown | 仅支持单向导出，不监听外部 Markdown 修改，也不会从 Obsidian 反向同步 |
| XLSX | 仅支持导出当前筛选结果，不支持从 XLSX 创建事件、字段映射、云表单同步或回写 |
| 日历 | 用于按提出日期回顾，或查看从创建到完成的处理区间；不支持排期、拖动日期、周视图、工时日历或日程提醒 |
| 提醒规则 | 自动关注阈值目前固定；显式提醒是单次提醒，不支持重复提醒和复杂规则 |
| 表单模板 | 内部存在固定模板解析与版本存储，但当前 UI 不支持增删字段、调整字段类型或发布自定义模板 |
| 离线升级安全 | 校验清单和 SHA-256 可发现损坏或篡改，但不能证明发布者身份；当前没有在线更新、代码签名验证或可信发布服务 |

### 当前不支持

- 多用户、团队分配、权限、评论、实时协作和云同步；
- 团队云 XLSX 导入、字段映射、定时同步或双向回写；
- Obsidian/Logseq 双向同步、外部 Markdown 监视和冲突合并；
- 内置 AI 总结、OCR、日志解析、代码分析或自动根因定位；
- 自定义状态流、任意自定义字段、用户可视化表单设计器；
- 统计大盘、图表报表、甘特图、项目计划和工单系统集成；
- 在线自动更新和后台下载；
- Windows ARM64 发布包。

Desk 聚焦个人事件记录、跟踪、提醒和材料整理。团队接力流程由独立的 Relay 负责。

## 发布状态

| 平台 | 当前状态 |
|---|---|
| macOS arm64 | 原生 Release、归档启动、滚动和升级回滚烟测已通过；尚未进行 Developer ID 签名和公证 |
| Windows 11 x86_64 | macOS 交叉构建和 PE 依赖闭包已通过；原生构建脚本已就绪，但尚未完成真实 Windows 11 原生构建和 GUI 人工验收 |
| Linux | 原生打包脚本已具备；尚未生成并完成 X11/Wayland 发布物验收 |

所有未签名、未公证或未经目标系统原生验收的压缩包均带 `-dev`。稳定发布前必须完成 [发布检查清单](docs/release-checklist.md)，不得仅删除文件名中的 `-dev`。

自动化测试覆盖工作区备份和恢复、离线升级回滚、XLSX/Markdown 导出、时间线编辑、CLI 并行写入、材料导入与归档等。各平台人工验收按[发布检查清单](docs/release-checklist.md)执行。

## 三分钟上手

假设刚收到“支付回调偶发超时，张三反馈”：

1. 按 `Ctrl/Cmd + N`，输入事件；按需补充分组、标签、人员、版本、服务和优先级。尚未开始排查时点“先记下”；立即处理时点“保存并开始处理”。
2. 在右侧输入“先查 14:20 前后的网关日志”，按 `Ctrl/Cmd + Shift + Enter` 记录进展。
3. 截图后直接在输入框粘贴；完整日志可以拖到输入框，文字与文件会保存为同一条记录。
4. 暂时等待外部反馈时点击“等待”，并设置“2 小时后”提醒。
5. 有新发现就继续在同一个输入框追加，不需要整理格式；记录页左侧会把到期提醒、久未处理和久未更新的事件置于“需要关注”，并突出关注时间。
6. 需要查找或整理事件时返回“事件管理”；点击任意事件进入独立记录页继续处理。
7. 需要按日期复盘时打开“事件日历”：默认查看当天收到的事件，也可切换为“按处理区间”查看当天仍在处理的事件。
8. 处理完点击“完成”，补充结论，然后点击“导出事件”选择目录。需要固定导出到 Obsidian 时，使用导出按钮右侧菜单设置默认目录；之后主按钮可直接导出。

“记录”按钮接受任意随笔；“记录进展”用于值得出现在列表摘要中的阶段结果；“结论”适合最终根因或解决办法。即使应用意外退出，输入框草稿仍会按事件恢复。

## 便携版使用

### Windows 11

1. 校验 `IssueTrace-2.1.4-windows-x86_64-dev.zip.sha256`。
2. 完整解压 ZIP 到任意可写目录，不要在压缩软件预览窗口中运行。
3. 双击 `IssueTrace.exe`。EXE、DLL、`plugins/` 和 `qml/` 必须保持原相对位置。

交叉构建包已检查 PE 依赖闭包，但正式分发前仍需在真实 Windows 11 x86_64 上做 GUI 验收。

### macOS

1. 完整解压 `IssueTrace-2.1.4-macos-<架构>-dev.zip`。
2. 打开 `IssueTrace.app`。开源开发包没有 Apple 商业签名；如被拦截，请在 Finder 中右键“打开”。

### Linux

1. 解压 `IssueTrace-2.1.4-linux-<架构>-dev.tar.gz`。
2. 运行目录中的 `./IssueTrace` 启动脚本。正式分发前应分别在 X11 和 Wayland 验证通知、托盘、剪贴板和文件对话框。

首次启动默认使用“文档/IssueTraceWorkspace”，也可以从“工具 → 切换工作区”选择其他目录。工作区应放在程序解压目录之外。本项目尚未发布，因此不提供其他产品名称、数据库文件名或工作区目录的兼容入口。

## 数据与导出

工作区结构：

```text
IssueTraceWorkspace/
├── issuetrace.db
├── attachments/<issue-uuid>/<attachment-uuid>.<ext>
├── backups/
├── exports/
└── workspace.json
```

不要手工编辑 `issuetrace.db`。附件以事件为目录归档，数据库只保存相对路径；删除采用软删除，原文件保留。工具菜单可以验证数据库完整性和附件大小，也可以创建或恢复完整备份。

恢复前请关闭使用同一工作区的其他 Desk 实例，并等待 CLI 和材料操作结束。Desk 取得独占锁后会在 `backups/` 写入恢复前快照。若进程在替换过程中中断，应用会暂停打开工作区，并提示保留原文件的恢复目录。

Markdown 导出结构：

```text
YYYYMMDDHH <问题单>-<事件标题>/
├── 事件记录.md
├── 事件总结.md
├── 图片/
└── 附件/
```

`事件记录.md` 按发生时间从早到晚写入全部记录，并在对应记录下面插入图片或附件链接；应用内时间线和详情进展则从新到旧展示，便于继续处理。`事件总结.md` 不复制时间线或自动列出附件，只提供事件概述、事件处理、事件解决、验证和遗留问题、后续建议和相关附件等提炼位置。目录名前十位是事件时间（本地时间，`YYYYMMDDHH`）。重复导出到同一事件目录时，IssueTrace 仅覆盖本次生成的同名 Markdown、图片和附件，不删除目录中的其他文件。

时间线附件在工作区内使用 UUID 文件名，避免重名与路径字符问题；界面和 Markdown 使用独立的展示名称。因此“重命名展示名称”不会移动真实文件，也不会使已经复制出去的绝对路径失效。

选择 Obsidian Vault 或其子目录作为导出位置时，IssueTrace 会在最终事件目录中逐个发布附件和 Markdown，使 Obsidian 的文件监听可以立即发现新笔记，无需再手动移动目录。

XLSX 一行一个事件，导出当前筛选结果；时间使用真正的 Excel 日期，首行冻结并启用筛选。文本始终按字符串写入，避免公式注入。

## 应用内更新（自动重启）

IssueTrace 是原生 C++/Qt 桌面程序，Windows、macOS 和 Linux 都无法在主程序仍运行时安全替换其全部可执行文件和动态库。因此这里的“热更新”定义为：用户在应用内发起更新，IssueTrace 自动保存草稿、退出、完成目录切换并重新打开；不要求用户手工覆盖文件，但会发生一次短暂重启。QML 或资源文件也不单独热补丁，以免程序与资源版本不一致。

从“工具 → 从新版压缩包升级”选择同平台、同架构且版本更高的完整 ZIP 或 tar.gz：

> 包内清单和哈希只能发现文件损坏或清单外文件，不能证明压缩包来自 IssueTrace 维护者。升级前必须从可信发布渠道获取压缩包，并单独核对该渠道发布的 SHA-256。

1. IssueTrace 保存当前事件的时间线草稿，验证并备份外部工作区。Windows 下若安全软件或索引器短暂占用备份临时目录，会重试目录发布；仍无法重命名时改用逐文件复制并再次验证备份完整性。
2. 独立升级程序验证归档路径、平台、架构、版本及逐文件 SHA-256。
3. 主程序退出后，新版在当前解压目录就地切换并启动。
4. 新版健康检查失败会恢复并自动重新打开旧版；成功后旧版保留为同级 `.previous` 目录。重新打开后会弹窗说明更新结果，详细过程写入便携目录同级的 `IssueTrace-update.log`。

升级不需要 HTTPS、更新服务器或安装器。也可以退出旧版，把新版解压到新目录，再选择原工作区。不要直接把新文件覆盖到运行中的旧目录。

## 技术栈与许可

- C++20：领域逻辑、SQLite 仓储、导出、备份和升级程序；
- Qt 6 Community（Core、Gui、Widgets、QML、Quick、Quick Controls 2）：跨平台桌面 UI、托盘与通知；
- SQLite + FTS5：本地数据和中文全文检索；
- libxlsxwriter + zlib：XLSX 导出；
- CMake、Ninja、LLVM/GCC/MinGW-w64：构建与测试。

IssueTrace 使用 `GPL-3.0-or-later`，运行时代码只使用开源许可的组件，不包含闭源 SDK、遥测、商业 Qt 模块或在线更新服务。构建 macOS/Windows 原生程序仍不可避免地使用目标操作系统提供的 SDK 和签名设施，详见 [开源策略](docs/open-source-policy.md)。发布包包含许可证、第三方声明、依赖锁、CycloneDX SBOM、逐文件清单和 SHA-256；正式分发时还必须同时提供对应源码包。

## 个人材料工作流

在事件记录页选择「导入材料」，可批量添加文件或剪贴板截图，填写说明后保存为一条时间线记录。从记录区拖入文件或粘贴截图也会进入同一预览。记录保存后可以修改类型。

「导入材料」和「归档材料」在后台运行，弹窗会显示处理状态。导入失败时可在原弹窗调整材料并重试。归档按所选记录生成独立目录，写入 `事件.md`、`时间线.md`，并按需生成 `attachment/` 和 `logs/`。事件描述、描述图片与结论随归档一起生成。清空记录选择后可仅归档事件概要。原有的「导出事件」仍可用于重复导出到 Obsidian。

启用桌面构建后会同时编译 `issuetrace-cli`。命令需要显式工作区目录，正常结果使用 JSON。常用命令如下：

```sh
issuetrace-cli local list --workspace "/path/to/IssueTraceWorkspace"
issuetrace-cli local show --workspace "/path/to/IssueTraceWorkspace" --event "<事件 ID>"
issuetrace-cli local import --workspace "/path/to/IssueTraceWorkspace" \
  --event "<事件 ID>" --type progress --file "callback.log" --text "已定位到回调延迟"
issuetrace-cli local archive --workspace "/path/to/IssueTraceWorkspace" \
  --event "<事件 ID>" --entry "<记录 ID>" --output "/path/to/existing/output"
```

`local init` 初始化工作区，`local create --title` 新建事件，`local record` 追加文本记录。`record` 和 `import` 支持 `--stdin`。`archive` 默认包含全部时间线记录，可重复指定 `--entry` 选择记录，或用 `--overview-only` 仅归档事件概要。默认查询仅返回事件和材料清单，需主动加 `--include-content` 才返回正文。CLI 不调用外部 AI 服务。将命令输出交给云端助手之前，应由调用方按任务范围选择可共享内容。

Desk 还提供 `local export` 批量归档、`local export-table` 导出事件明细 XLSX、`local report` 按日期、分组或标签汇总，以及 `local serve` 本机 API。AI 可以通过 API 或可选的 MCP 适配器查询事件。通过 `--allow-create` 和 `--allow-record`，可以分别启用创建事件和追加时间线记录。[Desk、Relay 与 AI 接入指南](docs/ai-integration.md)

## 构建与测试

### GitHub Actions 打包和发布

打开仓库 **Actions → Desk portable packages and release → Run workflow**，选择分支或标签。
运行结束后，在该次运行的 **Artifacts** 下载便携包和 SHA-256 校验文件。
工作流构建 Windows x86_64、macOS arm64、Linux x86_64 和 Linux arm64，
并从同一提交生成 Desk 对应源码包。手动运行只生成 `desk-portable-*` 构建产物。

推送新版本标签时，工作流要求标签为 `vMAJOR.MINOR.PATCH`，且与
`CMakeLists.txt` 中的版本一致。以下以 `2.1.4` 为例，
先提交对应版本和工作流并推送 `main`，再单独推送标签。

```sh
git push origin main
git tag -a v2.1.4 -m "IssueTrace Desk 2.1.4"
git push origin v2.1.4
```

也可以推送一条主题为 `release: prepare Desk v2.1.4` 的 `main` 提交。
工作流会打包该提交，校验通过后再创建指向该提交的标签和发布草稿。

如果标签已经推送且 GitHub 没有登记 Desk 发布运行，可在版本仍为
`2.1.4` 的 `main` 提交一条主题为 `release: build Desk v2.1.4` 的提交并推送。
工作流会从已有标签对应的提交打包并创建草稿。

全部平台的编译、测试、便携包冒烟及校验通过后，GitHub 会生成一个带自动
变更说明的 **预发布草稿**，附上四个 `-dev` 便携包、项目源码包及各自的
`.sha256`。已有同标签的 Release 会阻止自动创建。进入 **Releases** 核对
附件与发布说明，并按[发布检查清单](docs/release-checklist.md)验收后发布。

Desk 便携包与源码包保存到 `build/desk/artifacts/`，历史压缩包仍可从旧的 `build/artifacts/` 获取。Relay 运行包保存到 `build/relay/artifacts/`，由独立的 **Relay packages and release** 工作流测试、打包和创建预发布草稿。Desk 标签使用 `v*`，Relay 标签使用 `relay-v*`。两个产品均以 Windows x64、Linux x64/arm64 和 macOS Apple Silicon 为首批稳定发布目标。稳定验收见[发布检查清单](docs/release-checklist.md)。

单独构建、测试与打包 Relay：

```sh
cmake -S relay -B build/relay -DCMAKE_BUILD_TYPE=Release
cmake --build build/relay
ctest --test-dir build/relay --output-on-failure
bash relay/package.sh build/relay
```

纯核心构建：

```sh
cmake --preset core-debug
cmake --build --preset core-debug
ctest --preset core-debug --output-on-failure
```

macOS 桌面开发构建：

```sh
brew install cmake ninja qtbase qtdeclarative qtshadertools
cmake --preset macos-homebrew-debug
cmake --build --preset macos-homebrew-debug
ctest --preset macos-homebrew-debug --output-on-failure
```

### 版本号

应用显示版本、离线升级比较、压缩包名称、SBOM 和发布清单必须使用同一个版本号。正式打包前先修改 `CMakeLists.txt`：

```cmake
project(IssueTrace VERSION 2.1.4 LANGUAGES C CXX)
```

版本只支持 `1`、`1.2`、`1.2.3` 或 `1.2.3.4` 这样的纯数字格式。打包脚本虽然提供版本参数，但该参数只覆盖归档名称和发布元数据，不能覆盖已经编译进程序的 `PROJECT_VERSION`；因此不要只靠脚本参数发布新版本。

### 便携包

```sh
# macOS 原生包
./packaging/portable/macos/build-native.sh /opt/homebrew

# Linux 原生包
./packaging/portable/linux/build-native.sh /usr

# 对应源码包
./packaging/build-source-archive.sh
```

Desk 输出位于 `build/desk/artifacts/`。未经签名、公证或目标系统原生验收的包保留 `-dev` 后缀。

`build-native.sh` 必须在名称对应的目标系统上运行：macOS 脚本在 macOS
运行，Linux 脚本在 Linux 实机、虚拟机或 Linux CI 中运行。给 Linux
脚本传入 macOS 的 `/usr` 不会形成交叉编译环境。脚本会自动丢弃因项目
目录移动或重命名而失效的本平台 CMake 构建缓存，不影响源码和工作区。

### 在 macOS 构建 Linux 包

macOS 通过开源的 Podman，或 Docker CLI 配合 Colima，启动目标架构的
Linux 容器并在其中执行原生构建。默认生成 Linux x86_64 开发包：

```sh
# 二选一准备容器运行环境
brew install podman
podman machine init
podman machine start

# 或：brew install docker colima && colima start

./packaging/portable/linux/build-cross-macos.sh
```

需要 Linux arm64 包时执行：

```sh
./packaging/portable/linux/build-cross-macos.sh arm64
```

脚本会从已启动的 Podman、Docker/Colima 中自动选择可用引擎。需要明确指定
时可设置 `ISSUETRACE_CONTAINER_ENGINE=podman` 或
`ISSUETRACE_CONTAINER_ENGINE=docker`；Apple Silicon 模拟构建 x86_64 时
默认限制为 2 个并行任务，可通过 `ISSUETRACE_BUILD_JOBS` 调整。也可把
版本号作为第二个参数传入，例如：

```sh
ISSUETRACE_CONTAINER_ENGINE=docker ISSUETRACE_BUILD_JOBS=4 \
  ./packaging/portable/linux/build-cross-macos.sh x86_64 2.1.4
```

首次运行会构建包含 Qt 6.11.1、GCC、CMake 和 Ninja 的 Linux 构建镜像，
需要联网下载容器基础镜像及 Qt 开源二进制包；后续会复用本地镜像缓存。
容器内会完成 Release 编译、自动化测试、Qt 依赖部署、完整归档以及包内
升级和界面冒烟验证。输出位于 `build/desk/artifacts/` 并保留 `-dev` 标记；
公开发布前仍需在真实 Linux X11 和 Wayland 环境中人工验收。

### 在 macOS 交叉构建 Windows 11 包

macOS 可以生成供 Windows 11 x86_64 解压运行的完整便携 ZIP。构建前需要：

- Homebrew 的 CMake、Ninja 和 `mingw-w64`；
- `/opt/homebrew` 下的 macOS Qt 6.11.1，用于运行 `moc`、`rcc` 和 QML 编译工具；
- `build/toolchains/Qt` 下的 Windows x86_64 MinGW Qt 6.11.1 目标包，其中必须包含 `lib/cmake/Qt6/qt.toolchain.cmake` 和 Windows Qt DLL。

```sh
brew install cmake ninja mingw-w64

./packaging/portable/windows/build-cross-macos.sh ./build/toolchains/Qt /opt/homebrew
```

输出为：

```text
build/desk/artifacts/IssueTrace-<version>-windows-x86_64-dev.zip
build/desk/artifacts/IssueTrace-<version>-windows-x86_64-dev.zip.sha256
```
Ter
交叉构建会生成 EXE、Qt/MinGW 运行库、插件、QML 模块、许可证、SBOM、逐文件清单和校验和，并检查 PE 依赖闭包。macOS 不能完成 Windows GUI 运行验证；发布前仍必须在真实 Windows 11 x86_64 上验证首次启动、中文路径、工作区读写、剪贴板、文件对话框、通知、托盘、升级和回滚。当前不支持 Windows ARM64。

Windows 11 原生构建推荐使用 PowerShell：

```powershell
.\packaging\portable\windows\build-native.ps1 -QtRoot C:\Qt\6.11.1\mingw_64
```

具体依赖、自动发现规则、输出文件和验证步骤见 [Windows 便携包说明](packaging/portable/windows/README.md)。macOS 交叉构建脚本只生成带 `-dev` 标记的开发包；正式发布必须使用目标平台原生流水线。原生构建脚本会运行目标平台测试、部署实际需要的 Qt 模块，并生成发布清单、SBOM 和校验和。

应用图标以 `resources/icons/issuetrace.svg` 为源；安装 Qt SVG 和 `pkg-config` 后可运行 `./packaging/generate-icons.sh`，重建 macOS、Windows 和通用 PNG 图标。

设计细节见 [产品边界](docs/product-spec.md)、[架构](docs/architecture.md)、[数据模型](docs/issue-schema.md)、[实施状态](docs/implementation-plan.md) 和 [发布检查清单](docs/release-checklist.md)。
