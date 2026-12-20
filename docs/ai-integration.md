# IssueTrace Desk 的 AI 接入

Desk 管理个人工作区。本机 CLI 和 API 支持查询、创建、追加记录和导出。与 AI 客户端配合时，可以加载 [Desk 操作 Skill](../skills/issuetrace-desk/SKILL.md)。

使用 `issuetrace-cli local <command> --workspace <已有工作区>`。命令使用所选工作区的 SQLite 数据。下列示例使用 UTC 日期。

用户指定团队材料包时，使用 `issuetrace-cli local import-relay --workspace ./workspace --file ./IssueTrace-Relay-12-r3.zip`。本地事件 ID 从响应的 `eventId` 读取。通过 `get_event` 或 `local show` 核对 `event.relay.instanceId`、`event.relay.eventId` 和 `event.relay.revision`。这些字段记录本次导入来源，不能证明团队当前处理人或权限。导入仅支持本机文件操作，HTTP 和 MCP 不接受本地文件路径。
- 用户要求准备回传时，用 `local prepare-return --workspace <目录> --event <本地ID> --stdin --output <新文件.itr>` 生成草稿。只携带确认的团队进展和明确选择的 `--attachment <ID>`。`--minutes` 覆盖当前环节总分钟数，不能推断或累加。提示用户在 Relay 预览提交，生成文件不代表已提交。
- 需要移交或结案时，仅起草待审核文字。交接说明列出已验证事实、未解决事项、下一步和可分享材料。结案结论列出原因、解决方案、验证结果和遗留风险。标明未知项，不猜测工时或接手人。由当前处理人在 Desk 的 **回传到 Relay** 中选择操作并确认。离线文件只用于更新进展。

```sh
issuetrace-cli local create --workspace ./workspace --title "核对回调超时" --group "支付/接口" --tag "排查" --tag "回调" --owner "张三 111" --event-version "1.2" --service gateway --ticket INC-12 --priority high --text "查看网关日志"
issuetrace-cli local list --workspace ./workspace --group "支付" --tag "排查" --from 2026-12-01 --until 2027-01-01
issuetrace-cli local export --workspace ./workspace --group "支付" --output ./archives
issuetrace-cli local export-table --workspace ./workspace --tag "排查" --output events.xlsx
issuetrace-cli local export-html --workspace ./workspace --tag "排查" --output events.html
issuetrace-cli local report --workspace ./workspace --by month --from 2026-12-01 --until 2027-01-01 --output summary.xlsx
```

`export` 在已存在的输出目录中创建一个批次目录，每个事件复用 Desk 的 Markdown 材料归档。可用 `--overview-only` 省略时间线。`export-table` 写事件明细 XLSX。`export-html` 写可离线筛选和打印的报告，默认不带进展和结论正文。仅在需要正文时加 `--include-content`。分享范围以导出前的筛选条件为准。`report` 返回 JSON 汇总，提供 `--output` 时同时写入汇总 XLSX。

启动本机 API 前，给服务进程设置独立的随机环境变量 `ISSUETRACE_DESK_TOKEN`。例如在可用 OpenSSL 的终端中运行：

```sh
export ISSUETRACE_DESK_TOKEN="$(openssl rand -hex 32)"
issuetrace-cli local serve --workspace ./workspace --port 8410
```

Desk API 固定监听 `127.0.0.1`，请求须带 `Authorization: Bearer <令牌>`。默认只读。`--allow-create` 开启创建事件，`--allow-record` 开启追加时间线，两项可独立启用。持有该进程令牌的客户端可以调用已启用的操作。

| 方法 | 路径 | 用途 |
| --- | --- | --- |
| GET | `/api/v1/capabilities` | 查询当前连接的产品、权限、分页方式和时间单位 |
| GET | `/api/v1/events` | 查询元数据，`limit` 默认 100、最大 500，续页传入 `nextCursor` 作为 `cursor` |
| GET | `/api/v1/events/{id}` | 读取详情；显式传 `includeContent=1` 获取描述、结论和时间线正文 |
| GET | `/api/v1/events/report` | 汇总全部匹配事件 |
| GET | `/api/v1/events/export` | 导出全部匹配的元数据行 |
| POST | `/api/v1/events` | 创建事件，必填 `title`。可选 `reporter`、`owner`、`description`、`group`、`version`、`service`、`ticket`、`priority` 和 `tags` 数组 |
| POST | `/api/v1/events/{id}/records` | 追加 Markdown 时间线；JSON 使用 `type` 和 `content`，返回事件 ID、记录 ID、类型和 Unix 毫秒时间戳 |

### 个人事件从创建到导出

MCP 的 `create_event` 和 HTTP 创建接口使用相同的字段名。优先级可选 `low`、`normal`（默认）、`high`、`urgent`。每个标签单独传入，CLI 重复使用 `--tag`。CLI 创建事件时用 `--event-version` 指定事件版本，`--version` 显示程序版本。连接旧服务时，先查看 `get_capabilities()` 的 `createFields`。若缺少该字段，MCP 只允许使用原有的标题、提出人、描述、分组和标签。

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

写入成功返回 HTTP 201。未开启对应操作返回 403，事件不存在返回 404，字段不合法返回 400。

创建和追加支持请求头 `Idempotency-Key`，值为 1 至 128 个可见 ASCII 字符。对同一次操作的重试使用原键、原路径和相同的 JSON。服务持久保存首次成功的响应，重启后仍返回原事件或记录 ID。用同一个键提交不同的路径或正文会返回 409。原事件或记录被永久删除后，重试返回 410。工作区内两类写入共用键空间，为每次新操作使用新键。如果首次写入时没带键，超时后先查询确认结果。

## 查询和汇总约定

- 查询支持 `q`、`owner`、`status`、`group`、`tag`、`dateField`、`from` 和 `until`。分组路径按字面值匹配本组和子分组。
- MCP 将 `nextCursor` 原样交给 `page`，HTTP 使用 `cursor`，筛选条件保持一致。首轮固定 ID 集合和顺序，续页读取最新字段，跳过已删除事件。总数为初始匹配数。服务最多保留最近 8 个分页集合，10 分钟过期。收到 410 时丢弃本轮结果并重新查询。旧的 `offset` 仅用于兼容，更新期间可能漏项。完整报表优先直接调用汇总或导出接口。
- `trackedMs` 包含截至 `asOfMs` 的运行中计时，`settledMs` 只计已结束的时段。用 `timerRunning` 和 `timerStartedAtMs` 判断当前计时状态。CLI 的 XLSX 事件表也包含运行中的时间。
- `dateField` 默认为 `created`，也可使用 `updated` 或 `completed`。区间包含起点，排除终点。HTTP 使用 Unix 秒，CLI 也接受 UTC 日期。事件响应中的 `*Ms` 字段使用毫秒。
- `by` 支持 `group`、`tag`、`status`、`day` 和 `month`。一条事件可计入多个标签桶，`total` 为唯一事件数。

## 整理个人记录、交接与结案

配置 Desk MCP 后，可在支持提示词的客户端选 `draft_event`，传入本地 `event_id` 和 `purpose`。不支持提示词的客户端可直接调用同名工作流使用的只读工具，例如 `prepare_event_draft(event_id="本地事件ID", purpose="handoff")`。使用 Desk 本地 ID，不能把 Relay 编号直接当成本地 ID。

| 用途 | 传给模型的材料 | 示例请求 |
| --- | --- | --- |
| `personal` | 描述、记录、进展、结论 | 整理这次排查，把已验证事实与假设分开 |
| `progress` | 进展、结论和事件基本信息 | 起草当前进展、阻塞和下一步 |
| `handoff` | 进展、结论和事件基本信息 | 给接手人起草交接说明，标注仍需核对的材料 |
| `closure` | 同上 | 起草结案说明，列出验证缺口和遗留风险 |

**按选择起草**　从 Desk 回传窗口点 **选取记录… → 复制 AI 指令**。调用 `prepare_event_draft` 时原样传入指令中的 `record_ids`（1 至 20 个不同 ID）和 `expected_updated_at_ms`，保持 `offset=0`。工具只返回事件 ID、标题、状态、修改时间和所选记录，不附带整条事件的描述或结论。版本变化、记录缺失或超出用途范围时停止，回到 Desk 重新选择。不要移除筛选重试。

适配器从本机读取指定事件的详情，在本机筛选后返回。三种团队用途排除原始描述和普通笔记，所有用途都不返回附件清单、路径或文件内容。标题、进展与结论仍可能含敏感信息，请先核对模型服务是否适合接收这些内容。该筛选仅作用于草稿工具，通用 `get_event` 的权限不变。

程序按时间倒序每页最多返回 20 条记录，正文每项最多 1200 字符。使用 `nextOffset` 作为下次调用的 `offset`，为空时停止。若 `updatedAtMs` 变化则重新读取。对 `truncatedSources` 或未读页明确提示，不能把缺失内容当作已验证。AI 客户端依据记录 ID 生成待审核文字。完成后由人核对并粘贴到 Desk 关联事件的对应入口，预览后提交。不需要启用 MCP 写权限。

## MCP 配置

在 Python 3.10+ 的虚拟环境安装 `mcp>=1.12,<2`。在客户端添加名为 `issuetrace-desk` 的 stdio 服务，命令使用虚拟环境的 Python，参数为包内 `integrations/issue_trace_mcp.py` 的绝对路径。

| 环境变量 | 用途 |
| --- | --- |
| `ISSUETRACE_DESK_TOKEN` | Desk 本机 API 使用的令牌 |
| `ISSUETRACE_DESK_URL` | 可选，默认 `http://127.0.0.1:8410` |
| `ISSUETRACE_DESK_ALLOW_CREATE=1` | 注册 `create_event`，服务端须启用 `--allow-create` |
| `ISSUETRACE_DESK_ALLOW_RECORD=1` | 注册 `append_event_record`，服务端须启用 `--allow-record` |

连接后可运行 `get_capabilities()` 查询服务版本、本机身份、写入开关与查询约定。MCP 写入前会核对服务产品和写入权限，要求服务端支持此接口。旧版服务仍可用 CLI、直接 HTTP 和已有的 MCP 查询工具。MCP 创建和追加通过 `idempotency_key` 传入重试键。事件正文使用 `get_event(event_id, include_content=true)` 按需读取，批量文件通过 Desk CLI 导出。旧客户端的 `ISSUETRACE_ALLOW_CREATE` 和 `ISSUETRACE_ALLOW_RECORD` 可继续使用，新变量优先。

<a id="desk-draft-json"></a>
### 在 Desk 预览助手草稿

在回传窗口点 **选取记录 → 复制 AI 指令**。把指令发给已连接 Desk MCP 的客户端。成功后，助手应原样保留四个请求参数，另写正文和待确认项。下面的 ID 和时间仅为格式示例。

```json
{
  "event_id": "local-event-id",
  "purpose": "handoff",
  "expected_updated_at_ms": 1797000000000,
  "record_ids": ["progress-id", "conclusion-id"],
  "body": "已核对网关日志，确认请求到达服务。请接手人核对下游调用耗时。",
  "questions": ["是否已在预发环境复现？"]
}
```

团队用途的 `prepare_event_draft` 返回 `maxBodyUtf8Bytes`，上限为 16384。Desk 复制的指令另含扣除原稿与分隔符后可追加的字节数，以较小值为准。仅计算去除首尾空白后的 `body` 的 UTF-8 字节数，`questions` 不计入回传正文。超限时可以预览，但不能追加。

复制完整 JSON，点 **预览 AI 草稿**。也可复制含 JSON 的单个 Markdown 代码块。Desk 只在点击时读取剪贴板，拒绝超过 131072 个 UTF-16 代码单元的输入。事件、用途、版本和记录集合必须一致，记录顺序不限。校验用于防止误贴，无法验证事实或来源。若读取失败或版本已变，请重新选取并生成，不要自行修改版本号。核对后点 **追加草稿正文**，只追加 `body`，可继续编辑后再提交。
