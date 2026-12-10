---
name: issuetrace-events
description: Query, create, summarize, or export personal IssueTrace Desk events and shared Relay team events using the installed CLI, HTTP API, or optional MCP tools.
---

# IssueTrace 事件操作

先确认目标是个人 Desk 工作区还是团队 Relay。Desk 通过明确的工作区路径操作，Relay 使用已配置的服务地址和团队令牌。若两端都可用且目标不明，确认目标后再创建事件。

- 查询和结构化汇总可使用 MCP 的 `list_events`、`get_event`、`report_events` 或对应 CLI。只在任务需要时读取 Desk 的事件正文。
- 需要保存文件时使用 CLI。Desk 的 `export` 生成 Markdown 材料目录，`export-table` 生成事件 XLSX，`report --output` 生成汇总 XLSX。Relay 的 `export` 和 `report` 支持 JSON、CSV，单事件材料使用 `material`。
- 创建事件前确认目标、标题和分组。Relay 先用 `context` 核对分组 ID 和有效标签。创建请求超时后先查询是否已写入。
- 给 Desk 追加记录时先确认事件 ID。使用 `append_event_record` 或 `local record --event <ID>`，按用户意图选择 `note`、`progress` 或 `conclusion`。带本机附件时使用 `local import`。写入超时后先查时间线，再决定是否重试。
- 多页的 API 查询沿用相同过滤条件继续读取。需要计数时使用服务端汇总，并区分多标签桶计数和唯一事件总数。
- 日期区间含起点、排除终点。用户按当地时区描述日期时，转换为相应的 Unix 秒边界后查询。

[命令、HTTP 参数和 MCP 配置](../../docs/ai-integration.md)
