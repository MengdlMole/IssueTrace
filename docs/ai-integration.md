# IssueTrace Desk 的 AI 接入

Desk 管理个人工作区。本机 CLI 和 API 支持查询、创建、追加记录和导出。与 AI 客户端配合时，可以加载 [Desk 操作 Skill](../skills/issuetrace-desk/SKILL.md)。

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
| GET | `/api/v1/capabilities` | 查询当前连接的产品、权限、分页方式和时间单位 |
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

写入成功返回 HTTP 201。未开启对应操作返回 403，事件不存在返回 404，字段不合法返回 400。

创建和追加支持请求头 `Idempotency-Key`，值为 1 至 128 个可见 ASCII 字符。对同一次操作的重试使用原键、原路径和相同的 JSON。服务持久保存首次成功的响应，重启后仍返回原事件或记录 ID。用同一个键提交不同的路径或正文会返回 409。原事件或记录被永久删除后，重试返回 410。工作区内两类写入共用键空间，为每次新操作使用新键。如果首次写入时没带键，超时后先查询确认结果。

## 查询和汇总约定

- 查询支持 `q`、`owner`、`status`、`group`、`tag`、`dateField`、`from` 和 `until`。分组路径会匹配子分组，列表通过 `nextOffset` 续页。
- `dateField` 默认为 `created`，也可使用 `updated` 或 `completed`。区间包含起点，排除终点。HTTP 使用 Unix 秒，CLI 也接受 UTC 日期。事件响应中的 `*Ms` 字段使用毫秒。
- `by` 支持 `group`、`tag`、`status`、`day` 和 `month`。一条事件可计入多个标签桶，`total` 为唯一事件数。

## MCP 配置

在 Python 3.10+ 的虚拟环境安装 `mcp>=1.12,<2`。在客户端添加名为 `issuetrace-desk` 的 stdio 服务，命令使用虚拟环境的 Python，参数为包内 `integrations/issue_trace_mcp.py` 的绝对路径。

| 环境变量 | 用途 |
| --- | --- |
| `ISSUETRACE_DESK_TOKEN` | Desk 本机 API 使用的令牌 |
| `ISSUETRACE_DESK_URL` | 可选，默认 `http://127.0.0.1:8410` |
| `ISSUETRACE_DESK_ALLOW_CREATE=1` | 注册 `create_event`，服务端须启用 `--allow-create` |
| `ISSUETRACE_DESK_ALLOW_RECORD=1` | 注册 `append_event_record`，服务端须启用 `--allow-record` |

连接后可运行 `get_capabilities()` 查询服务版本、本机身份、写入开关与查询约定。MCP 写入前会核对服务产品和写入权限，要求服务端支持此接口。旧版服务仍可用 CLI、直接 HTTP 和已有的 MCP 查询工具。MCP 创建和追加通过 `idempotency_key` 传入重试键。事件正文使用 `get_event(event_id, include_content=true)` 按需读取，批量文件通过 Desk CLI 导出。旧客户端的 `ISSUETRACE_ALLOW_CREATE` 和 `ISSUETRACE_ALLOW_RECORD` 可继续使用，新变量优先。
