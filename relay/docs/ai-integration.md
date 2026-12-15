# IssueTrace Relay 的 AI 接入

Relay 管理团队事件。团队助手使用独立的 Relay 成员身份和令牌，可加载 [Relay 操作 Skill](../skills/issuetrace-relay/SKILL.md)。

团队 HTTP API 沿用启动参数 `--listen <IP>` 和端口配置。使用服务实际地址，例如 `http://192.168.1.50:8400`，并使用 Relay 成员令牌。团队已有 HTTPS 地址时可直接用该地址。

```sh
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http submit --title "核对回调超时" --group payments --tag 排查
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http list --group payments --tag 排查 --from 2026-12-01
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http report --by tag --group payments --format csv --output summary.csv
issuetrace-relay-cli --url http://192.168.1.50:8400 --allow-http export --group payments --format csv --output events.csv
```

先给 CLI 设置 `ISSUETRACE_RELAY_TOKEN`。创建和检索使用 `POST /api/v1/events`、`GET /api/v1/events`。团队分组使用 ID。`GET /api/v1/events/report` 返回汇总，`GET /api/v1/events/export` 返回匹配的表格明细，默认 JSON，`format=csv` 返回可在 Excel 中打开的 CSV。单事件附件及时间线 ZIP 使用 `GET /api/v1/events/{id}/material` 或 `material <id> --output event.zip`，适用现有处理人权限。

## 查询和跟催

事件摘要和详情中的 `progress` 保留最近一次进展正文。优先读取 `latestProgress` 的 `actor`、`at`、`stage` 和 `text`，阶段编号从 1 开始。处理中的事件用 `stageStartedAt` 表示本次接手时间。若 `currentStageProgress` 为 null，当前阶段尚无进展或已经结束。不要把上一阶段的内容算作当前处理人的进展，即使两次接手者相同。

- 显式填写团队分组 ID。列表通过 `nextCursor` 续页，并保持筛选与排序不变。
- `dateField` 默认 `created`，也可使用 `updated` 或 `completed`。区间包含起点，排除终点。API 时间使用 Unix 秒，CLI 也接受 UTC 日期。
- `by` 支持 `group`、`tag`、`status`、`day` 和 `month`。同一事件可计入多个标签桶，`total` 为唯一事件数。
- 使用 `GET /api/v1/events?followup=1` 或 `issuetrace-relay-cli list --followup` 获取跟催对象和原因。可用相同筛选做汇总及导出。由助手根据进展草拟催办信息，服务端提供责任人和到期时间。

团队提交可传 `Idempotency-Key` 请求头，或给 MCP 的 `create_event` 传 `idempotency_key`。键为 1 至 128 个可见 ASCII 字符，按提交人和 Relay 数据库隔离。在同一身份下，以原键和相同 JSON 重试仍会得到首次成功的响应。不同正文复用原键返回 409。提交前仍需有效的团队身份。

## MCP 配置

在 Python 3.10+ 的虚拟环境安装 `mcp>=1.12,<2`。在客户端添加名为 `issuetrace-relay` 的 stdio 服务，命令使用虚拟环境的 Python，参数为包内 `integrations/issuetrace_relay_mcp.py` 的绝对路径。

| 环境变量 | 用途 |
| --- | --- |
| `ISSUETRACE_RELAY_URL` | Relay HTTP 或 HTTPS 地址，默认 `http://127.0.0.1:8400` |
| `ISSUETRACE_RELAY_TOKEN` | Relay 成员或团队助手令牌 |
| `ISSUETRACE_RELAY_ALLOW_CREATE=1` | 注册团队事件提交工具，仍受 Relay 身份授权限制 |
| `ISSUETRACE_RELAY_ALLOW_HTTP=1` | 显式允许访问可信内网的明文 IP 地址 |

连接后用 `get_capabilities()` 查看服务版本、当前身份和服务端权限，用 `get_relay_catalog()` 获取可用分组和标签。加 `include_members=true` 时返回成员目录，标签为 `null` 时可自由填写。MCP 提交前会核对服务产品和写入权限，要求服务端支持能力发现接口。跟催使用 `list_events(filters={"followup": true})`。事件 ID 使用数字字符串，例如 `"42"`。

旧配置如果通过通用脚本和 `ISSUETRACE_TARGET=relay` 连接，请把脚本路径改到 Relay 发行包中的入口。旧 `ISSUETRACE_ALLOW_CREATE` 和 `ISSUETRACE_ALLOW_HTTP` 可继续使用，新变量优先。
