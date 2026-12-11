---
name: issuetrace-desk
description: Query, create, append to, summarize, and export personal IssueTrace Desk events in a local workspace.
---

# IssueTrace Desk 个人事件

- 明确要使用的个人工作区。用本机 MCP 的 `get_capabilities` 核对连接和写入开关，或给 CLI 传入包含 `issuetrace.db` 的 `--workspace` 目录。
- 接到记录请求时创建事件，返回事件 ID。给既有事件追加时先核对 ID，并按用户意图选择 `note`、`progress` 或 `conclusion`。附件通过 `local import` 加入。通过 MCP 写入时给本次操作分配 `idempotency_key`，超时后沿用原键和原参数重试。
- 查询时按需加载正文。用 `local export` 批量保存 Markdown，`local export-table` 保存事件 XLSX，`local report --output` 保存汇总 XLSX。
- 时间区间含起点、排除终点。用户以本地日期描述区间时，先转换 Unix 秒边界再查询。标签桶计数可能重叠。

[Desk API、CLI 与 MCP 接入指南](../../docs/ai-integration.md)
