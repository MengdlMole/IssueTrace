---
name: issuetrace-relay
description: Query, submit, triage, follow up, and export shared IssueTrace Relay team events using the team's service and identity.
---

# IssueTrace Relay 团队事件

- 用 `get_capabilities` 核对 Relay 实例和当前身份。引用事件时使用数字 ID，按需提供事件链接。
- 提交前核对 `get_relay_catalog` 返回的有效分组和标签。需要人员信息时才请求成员列表。分类不明确时先梳理现象与证据，并查找可能的重复事件。
- 用 `list_events(filters={"followup": true})` 查找跟催对象。基于服务端返回的原因、责任人和到期时间起草信息。跨页保留同一筛选条件。
- 跟催前核对 `currentStageProgress`。若为空，不能把 `latestProgress` 当作本次接手后的进展。引用历史进展时标明实际提交人和时间。
- CSV、JSON 和材料 ZIP 通过 Relay CLI 导出。团队状态更新、领取与移交通过 Relay 工作流完成。提交或上传前检查要共享的材料范围。MCP 提交时传入 `idempotency_key`，用原键和原参数重试同一次提交。

[Relay API、CLI 与 MCP 接入指南](../../docs/ai-integration.md)
