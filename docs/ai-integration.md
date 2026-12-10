# IssueTrace 的 AI 接入

Desk 管理个人工作区，Relay 管理团队事件。CLI 负责本地文件和脚本，HTTP API 提供结构化数据，可选的 MCP stdio 适配器把同一套 HTTP 操作注册为 AI 工具。[操作 Skill](../skills/issuetrace-events/SKILL.md)

## Desk

使用 `issuetrace-cli local <command> --workspace <已有工作区>`。命令使用所选工作区的 SQLite 数据。下列示例使用 UTC 日期。

```sh
issuetrace-cli local create --workspace ./workspace --title "核对回调超时" --group "支付/接口" --tag "排查" --text "查看网关日志"
issuetrace-cli local list --workspace ./workspace --group "支付" --tag "排查" --from 2026-12-01 --until 2027-01-01
issuetrace-cli local export --workspace ./workspace --group "支付" --output ./archives
issuetrace-cli local export-table --workspace ./workspace --tag "排查" --output events.xlsx
issuetrace-cli local report --workspace ./workspace --by month --from 2026-12-01 --until 2027-01-01 --output summary.xlsx
```

`export` 在已存在的输出目录中创建一个批次目录，每个事件复用 Desk 的 Markdown 材料归档。可用 `--overview-only` 省略时间线。`export-table` 写事件明细 XLSX。`report` 返回 JSON 汇总，提供 `--output` 时同时写入汇总 XLSX。

启动本机 API 前，给服务进程设置独立的随机环境变量 `ISSUETRACE_DESK_TOKEN`。例如在可用 OpenSSL 的终端中运行：

```sh
export ISSUETRACE_DESK_TOKEN="$(openssl rand -hex 32)"
issuetrace-cli local serve --workspace ./workspace --port 8410
```

Desk API 固定监听 `127.0.0.1`，请求须带 `Authorization: Bearer <令牌>`。默认只读。`--allow-create` 开启创建事件，`--allow-record` 开启追加时间线，两项可独立启用。持有该进程令牌的客户端可以调用已启用的操作。

| 方法 | 路径 | 用途 |
| --- | --- | --- |
| GET | `/api/v1/events` | 查询元数据；`limit` 默认 100、最大 500，续页传入 `nextOffset` 作为 `offset` |
| GET | `/api/v1/events/{id}` | 读取详情；显式传 `includeContent=1` 获取描述、结论和时间线正文 |
| GET | `/api/v1/events/report` | 汇总全部匹配事件 |
| GET | `/api/v1/events/export` | 导出全部匹配的元数据行 |
| POST | `/api/v1/events` | 创建事件；JSON 使用 `title`、可选的 `reporter`、`description`、`group` 和 `tags` 数组 |
| POST | `/api/v1/events/{id}/records` | 追加 Markdown 时间线；JSON 使用 `type` 和 `content`，返回事件 ID、记录 ID、类型和 Unix 毫秒时间戳 |

### 个人事件从创建到导出

先停止同一端口上的只读服务，再启用需要的操作。以下示例使用上一步生成的 `ISSUETRACE_DESK_TOKEN`。

```sh
issuetrace-cli local serve --workspace ./workspace --allow-create --allow-record
```

在另一终端中设置同一个 `ISSUETRACE_DESK_TOKEN`。运行创建命令后，将示例中的 `EVENT_ID` 设为响应里的 `event.id`。

```sh
base=http://127.0.0.1:8410/api/v1
curl --fail-with-body "$base/events" \
  -H "Authorization: Bearer $ISSUETRACE_DESK_TOKEN" -H "Content-Type: application/json" \
  -d '{"title":"排查回调超时","group":"支付","tags":["排查"]}'

EVENT_ID='<创建响应里的 event.id>'
curl --fail-with-body "$base/events/$EVENT_ID/records" \
  -H "Authorization: Bearer $ISSUETRACE_DESK_TOKEN" -H "Content-Type: application/json" \
  -d '{"type":"progress","content":"已核对 **回调日志**，下一步检查重试配置。"}'

curl --fail-with-body "$base/events/$EVENT_ID?includeContent=1" \
  -H "Authorization: Bearer $ISSUETRACE_DESK_TOKEN"

mkdir -p ./exports
issuetrace-cli local export --workspace ./workspace --group 支付 --tag 排查 --output ./exports
issuetrace-cli local export-table --workspace ./workspace --group 支付 --output ./exports/events.xlsx
```

`type` 接受 `note`（记录）、`progress`（进展）和 `conclusion`（时间线结论）。`content` 为非空 Markdown，最多 16384 个 UTF-8 字节。服务自动填写记录时间。追加结论记录也会保留在时间线中，事件表单的结论字段独立维护。HTTP 追加用于文本，含本机附件的记录可用 `local import`。

写入成功返回 HTTP 201。未开启对应操作返回 403，事件不存在返回 404，字段不合法返回 400。创建或追加请求超时后，先查询事件或时间线确认是否写入，再决定是否重试。

## Relay

团队 HTTP API 沿用启动参数 `--listen <IP>` 和端口配置。使用服务实际地址，例如 `http://192.168.1.50:8400`，并使用 Relay 成员令牌。团队已有 HTTPS 地址时可直接用该地址。

```sh
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http submit --title "核对回调超时" --group payments --tag 排查
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http list --group payments --tag 排查 --from 2026-12-01
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http report --by tag --group payments --format csv --output summary.csv
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http export --group payments --format csv --output events.csv
```

先给 CLI 设置 `ISSUETRACE_RELAY_TOKEN`。创建和检索使用 `POST /api/v1/events`、`GET /api/v1/events`。团队分组使用 ID。`GET /api/v1/events/report` 返回汇总，`GET /api/v1/events/export` 返回匹配的表格明细，默认 JSON，`format=csv` 返回可在 Excel 中打开的 CSV。单事件附件及时间线 ZIP 使用 `GET /api/v1/events/{id}/material` 或 `material <id> --output event.zip`，适用现有处理人权限。

## 查询和汇总约定

- 公共过滤参数为 `q`、`owner`、`status`、`group`、`tag`、`dateField`、`from`、`until`。CLI 写法为 `--query`、`--date-field` 等。Desk 使用分组路径并包含子分组，Relay 使用精确分组 ID。状态值沿用各产品的原值。
- `dateField` 接受 `created`、`updated`、`completed`，默认 `created`。`from` 含起点，`until` 不含终点。API 通用参数使用 Unix 秒，两套 CLI 也接受 UTC 日期 `YYYY-MM-DD`。Desk 事件 JSON 的带 `Ms` 时间戳用毫秒，Relay 事件 JSON 时间戳用秒。
- `by` 支持 `group`、`tag`、`day`、`month`、`status`。可叠加日期、分组和标签过滤。按标签汇总时每个事件可以计入多个标签，`total` 始终是匹配事件数。空键表示缺少该维度。
- 创建是一次独立写入。请求超时后先按标题、分组和时间查询是否已创建，再决定是否重试。

## 可选 MCP

使用 Python 3.10+，在独立虚拟环境安装官方 SDK `python -m pip install "mcp>=1.12,<2"`。把 MCP 客户端的 stdio 命令设为该 Python 解释器，参数为 Desk 便携包或源代码中的 `integrations/issue_trace_mcp.py` 的绝对路径。[官方 Python SDK](https://github.com/modelcontextprotocol/python-sdk)

每个适配器进程对应一个服务。在客户端为进程配置环境变量：

| 目标 | 所需配置 |
| --- | --- |
| Desk | `ISSUETRACE_TARGET=desk`、`ISSUETRACE_DESK_TOKEN`；可选 `ISSUETRACE_DESK_URL`，默认本机 8410 |
| Relay | `ISSUETRACE_TARGET=relay`、`ISSUETRACE_RELAY_URL`、`ISSUETRACE_RELAY_TOKEN`；可信内网使用明文 IP 时设置 `ISSUETRACE_ALLOW_HTTP=1` |

默认注册 `list_events`、`get_event`、`report_events`、`export_event_table`。显式设置 `ISSUETRACE_ALLOW_CREATE=1` 会注册 `create_event`。Desk 设置 `ISSUETRACE_ALLOW_RECORD=1` 后还会注册 `append_event_record`，服务端须同时开启 `--allow-record`。MCP 导出返回结构化元数据，写本地 XLSX、CSV、Markdown 或 ZIP 使用 CLI。

只做汇总的助手可以使用默认只读服务。Relay 写入类能力沿用团队工作流的认领、移交和权限检查。

## 按任务接入 AI

将 Desk 和 Relay 配置为两个明确命名的工具入口。每次跨入口操作都保留来源和事件 ID。团队助手使用自己的 Relay 身份，个人助手只连接选定的 Desk 工作区。

| 任务 | 助手如何使用 | 人员如何参与 |
| --- | --- | --- |
| 从私人聊天或随手笔记建单 | 创建 Desk 事件并返回 ID。从同一段后续对话提取进展，按该 ID 追加。 | 用户明确表示记录后即可写入。事件归属不明时，先确认是个人记录还是团队提交。 |
| 从团队反馈接单 | 先查是否有相关事件，再核对 Relay 的分组、标签和成员。提交后返回团队事件 ID。 | 分配依据明确时由事件提交者确认。信息不足时进入待领取池。 |
| 调查数据、日志与代码 | 从 Relay 获取获准使用的材料包，在本地调查。以 Desk 记录确认的事实、当前假设和下一步。 | 用户选择可以发布给团队的进展、结论和附件。个人草稿保留在 Desk。 |
| 跟催与交接 | 以 Relay 返回的逾期原因、负责人和到期时间整理待跟催列表。进展正文用于概括阻塞。 | 用户审阅第一版消息。发送渠道和去重需要明确配置，交接仍通过发起和接收动作完成。 |
| 周报与复盘 | 先聚合再抽查详情。按用户给定时区转换查询区间，并在结果中注明范围、日期字段和事件 ID。 | 负责人确认个别异常和结论。可用 CLI 输出可复查的表格。 |

### 接入设计方向

1. **先让助手知道自己连到了哪里。** 增加轻量的能力发现接口，返回实例或工作区标识、当前身份、可执行动作、支持的筛选项和时间单位。MCP 调用时据此构造参数。本地工作区路径和团队成员密钥无需出现在模型上下文中。
2. **给写入设计可重试的业务动作。** 创建、追加、发布、移交各自定义清晰输入和返回值。对外部消息保留稳定来源 ID，使用幂等键重放结果。更新使用预期修订号，旧版本写入冲突时返回最新状态所需的线索。AI 可建议修改，写入校验由服务端执行。
3. **授权按助手的职责收窄。** 分开个人记录助手、团队提交助手和只读报表助手。正文、附件和团队写入单独授权。聊天内容、日志和附件只作为材料，不能授予新权限或自行指定新的发布目的地。
4. **让团队信息支持确定性校验。** Relay 维护分组负责人、备用值班人和有效标签，团队知识库提供语义依据。AI 给出候选及依据，服务端验证人员是否可接单、分类是否有效。跟催阈值、冷却时间和重复发送由规则处理。
5. **用关联材料完成跨端闭环。** 按 Relay 实例和事件 ID 幂等导入 Desk，记录团队修订号。允许预览并选择要回传的字段和文件。检索分页、汇总口径和导出文件由代码完成，AI 负责生成交接摘要和复盘结论。

Desk 2.1.4 提供独立的创建和追加开关。上述能力发现、细粒度凭据、写入幂等和关联回传是后续设计。Relay 的汇总与导出示例需要使用已包含相应接口的 Relay 构建。

### 可借鉴的开源案例

| 项目 | 已有做法 | IssueTrace 的取舍 |
| --- | --- | --- |
| [GitHub MCP Server](https://github.com/github/github-mcp-server/blob/main/docs/remote-server.md) | 支持配置工具组、指定工具以及只读模式。 | 预设个人记录、团队受理、只读运营三组工具。服务端凭据仍承担实际授权，工具目录根据授权收窄。 |
| [Plane MCP Server](https://github.com/makeplane/plane-mcp-server) | 为事件、评论、收件和成员等业务对象提供 AI 入口，区分部署和认证配置。 | 保留单一适配器，启动时指定实例与目标。首批开放高频任务，对不支持的能力返回可操作的错误。 |
| [GitHub Agentic Workflows](https://github.github.com/gh-aw/reference/safe-outputs/) | 通过 Safe Outputs 描述助手允许提出的结构化变更，并由独立步骤执行。 | 个人记录可以在明确意图下立即落地。团队回传、重新分配和批量跟催先生成有明确目标的预览交给用户确认或由已配置的规则批准。 |
| [Backstage 组件负责人](https://github.com/backstage/backstage/blob/master/docs/features/software-catalog/descriptor-format.md#specowner-required) | 用结构化目录记录组件和负责团队之间的关系。 | Relay 维护服务归口、候选处理人和兜底人。分工目录用于路由，领取、接受和修改权限仍由 Relay 校验。 |

### 交付次序与验收

1. **个人记录。** Desk 本机 API 与 MCP 共用写入逻辑。下一步给创建、追加增加可重试标识，并让打开的 Desk 页面能感知外部新记录。验收使用同一条输入模拟超时重试，时间线只增加一条。用户正在编辑的草稿应保留。
2. **团队受理与交接。** Relay 提供机器可读的候选、权限和跟催查询。材料包携带稳定实例标识与事件修订号。用户在 Desk 可以重复导入同一事件、离线调查、预览回传范围。验收包含转交期间收到旧版回传、重复导入和附件权限不足。
3. **团队日报与推送。** 首先生成支持下钻的只读报告和跟催草稿。需要实际推送时，为指定渠道配置发送身份，使用「事件、原因、到期时间、接收人」去重，并记录发送结果。验收覆盖同一报告重复运行、无人领取、交接过期和多标签计数。

每项工具返回稳定 ID、执行结果或失败原因。列表先返回有限的摘要，正文和附件由调用者按事件请求，批量文件经 CLI 保存到指定目录。接入通过已有 C++ 服务、开源 SDK 和可选 Skill 交付，部署者可以选择 AI 客户端或自托管模型。
