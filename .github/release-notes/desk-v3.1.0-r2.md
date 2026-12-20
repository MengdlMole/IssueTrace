## 新增功能

- 在「事件管理」中筛选事件后，点击「导出报告」生成单文件 HTML。浏览器离线打开即可组合筛选、排序、展开事件和打印，统计随筛选结果更新。
- 新增 `issuetrace-cli local export-html` 命令。默认只导出概要，使用 `--include-content` 可加入最新进展和结论正文。分享前请先在 Desk 或 CLI 限定范围，浏览器筛选只改变显示。

## 下载与升级

本次为 Desk 3.1.0 第二次构建，新增 HTML 报告。程序版本仍为 3.1.0，Relay 无需更新。

已使用 3.1.0 的用户请先备份工作区，退出旧程序，解压到新目录并选择原工作区。同版本包无法通过内置升级器安装。请下载与你的系统和架构匹配的便携包，并用同名 `.sha256` 文件校验。`-dev` 包仍需完成签名或目标系统验收。

[用户手册](https://github.com/MengdlMole/IssueTrace/blob/v3.1.0-r2/docs/user-manual.md) · [完整变更](https://github.com/MengdlMole/IssueTrace/compare/v3.1.0...v3.1.0-r2)
