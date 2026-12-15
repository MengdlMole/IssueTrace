# IssueTrace 发布检查清单

## 发布等级

- **开发包**：文件名带 `-dev`，可用于开发者或受控内部测试，不承诺操作系统信任提示、兼容性或无障碍验收。
- **候选版**：三个目标系统均由原生流水线构建并通过自动测试，但仍在进行人工验收。
- **稳定版**：下列所有项目都有可追溯证据，文件名才可以移除 `-dev`。

## 首批稳定版平台

| 平台 | Desk | Relay |
|---|---|---|
| Windows 11 x64 | 便携 ZIP | 服务端 ZIP |
| Ubuntu 24.04 x64、arm64 | 两种架构的便携包 | 两种架构的服务端包 |
| macOS Apple Silicon | 便携应用包 | 服务端包 |

Desk 和 Relay 分别记录受测版本、候选包 SHA-256、目标系统和测试结果。GitHub 的版本标签先创建各自的预发布草稿。通过下面适用于各产品的检查后，由发布人确认最终附件并发布稳定版。

## 签名候选包

先核对 GitHub 构建提交、源代码包和候选包的 SHA-256，再把各个候选包解压到空目录。签名工具需要 Python 3.9+、CMake 和对应原生系统。它在输出目录暂存签名与包内测试，检查全部通过后生成归档和校验文件。最终稳定发布使用新的版本号供已安装候选版的 Desk 执行离线升级。

### macOS

在 Apple Silicon Mac 上准备 Developer ID Application 身份和已保存的 `notarytool` 钥匙串配置。Desk 构建时用环境变量 `ISSUETRACE_BUNDLE_IDENTIFIER` 设置发布者控制的 bundle ID，并使用同一 ID 进行签名预检。

```sh
python3 packaging/finalize-signed-release.py desk macos "$desk_version" \
  "$desk_candidate" "$signed_output" --bundle-id "$desk_bundle_id" \
  --identity "$developer_id" --notary-profile "$notary_profile"

python3 packaging/finalize-signed-release.py relay macos "$relay_version" \
  "$relay_candidate" "$signed_output" \
  --identity "$developer_id" --notary-profile "$notary_profile"
```

Desk 保留离线更新兼容的 ZIP。签名工具对主应用、内嵌库、CLI 和更新器签名，并在公证后给主应用装订票据。最终 ZIP 解包后会再次验证票据与更新清单。Relay 使用可挂载的 DMG，磁盘映像公证并装订票据后，从挂载内容执行服务端端到端测试。

### Windows

准备 PowerShell 7、发布者签名服务或证书，以及签名证书的 SHA-256 指纹。配置一个可执行的签名适配器或 PowerShell 脚本，按顺序接收输入和输出两个路径，输出带 RFC 3161 时间戳的 Authenticode 签名文件。适配器可使用开源 `osslsigncode` 接入证书或硬件签名。凭据保存在发布系统的密钥存储中。

```powershell
py -3 packaging/finalize-signed-release.py desk windows $deskVersion `
  $deskCandidate $signedOutput --windows-signer $signer `
  --windows-cert-sha256 $certificateSha256

py -3 packaging/finalize-signed-release.py relay windows $relayVersion `
  $relayCandidate $signedOutput --windows-signer $signer `
  --windows-cert-sha256 $certificateSha256
```

工具在目标系统验证签名信任状态、时间戳和证书指纹，随后重新归档并执行包内测试。Desk 的更新清单包含重新签名后的文件摘要。可以给上述命令追加 `--check`，只检查候选目录及 Desk 清单。

## 稳定发布硬门槛

### 产品与身份

- [ ] 确认产品名称、域名、代码托管组织和应用标识符可以合法、长期使用；
- [ ] 确定唯一发布渠道和维护者身份；
- [ ] 为 Windows 与 macOS 使用稳定、可验证的发布者身份。

### 原生构建与系统验收

- [ ] Windows 11 x86_64 原生构建；验证首次启动、中文/长路径、剪贴板图片、拖放附件、托盘通知、XLSX/Markdown 导出和升级回滚；
- [ ] macOS 13+ arm64 原生构建；完成 Developer ID 签名、公证、Gatekeeper、通知、剪贴板、文件权限和升级回滚验证；
- [ ] Linux x86_64 和 arm64 以 Ubuntu 24.04 为首批基线；Desk 在目标架构验证 X11 与 Wayland；
- [ ] 核对四个平台的 Desk 原生 CI 和 Relay 原生 CI，失败时从对应的 `ctest-desk-*` 或 `ctest-relay-*` 下载诊断日志。
- [ ] 核对解压后的程序、MCP、Skill 和产品边界。Desk 的界面交互由 `issuetrace_ui_smoke` 验证，正式包只通过受支持的健康检查和 CLI 验证。默认便携包测试使用同一包模拟低版本，单独记录真实跨版本升级结果。没有 CLI 的历史包需为升级测试提供 `PREVIOUS_WORKSPACE` 与 `PREVIOUS_EVENT_TITLE`。
- [ ] 至少执行一次从上一候选版本升级，并验证失败回滚和工作区数据不变；
- [ ] 使用至少 1,000 条时间线和多种大附件做性能、磁盘空间不足与异常退出测试；
- [ ] 完成键盘操作、缩放、高对比度和屏幕阅读器基础验收。

### Relay 服务验收

- [ ] 四种目标架构从解包产物启动，验证配置和数据库所在的中文或带空格路径；
- [ ] 使用跨机器的 HTTPS 反向代理验证成员登录、CLI、队列、多人接力和助手权限；
- [ ] 使用上一候选版数据库做备份、升级和恢复演练，核对事件、处理阶段、操作历史及成员配置；
- [ ] 验证并发认领和重复请求、凭据撤销、数据库写入失败与进程重启；
- [ ] 检查 Windows 服务端包的 PE 依赖与发布者签名，以及 macOS 服务端包的依赖、签名和公证；
- [ ] 核对 Relay 的源代码、第三方许可和运行依赖证据。

### 安全与数据

- [ ] 发布归档只包含清单声明的文件，拒绝绝对路径、路径穿越、重复路径和越界符号链接；
- [ ] 对归档炸弹、磁盘空间不足、被篡改清单和超大文件做负向测试；
- [ ] 外部发布页提供独立 SHA-256；应用内完整性检查不得描述成发布者身份验证；
- [ ] 完成全新工作区、备份、恢复、schema 升级和未来版本拒绝测试；
- [ ] 明确崩溃后的日志位置和用户可执行的恢复步骤。

### 许可与供应链

- [ ] 源码进入版本控制，发布 commit 不含未提交改动，并创建不可变版本 tag；
- [ ] 发布二进制包、对应源码包及各自 SHA-256；
- [ ] 若走 GitHub Actions，标签与应用版本一致，四个平台的构建及包内冒烟都通过，草稿附件和校验文件齐全；
- [ ] `LICENSE`、`THIRD_PARTY_NOTICES.md`、平台依赖锁和 CycloneDX SBOM 与最终载荷一致；
- [ ] Qt、libxlsxwriter、zlib、SQLite 和编译器运行库的版本、许可与公开源码地址可追溯；
- [ ] 对最终压缩包运行恶意软件扫描，并保存构建日志、测试日志和校验和。

## 2.1.0 历史验收记录

| 项目 | 状态 |
|---|---|
| macOS arm64 原生 Release、滚动和升级回滚烟测 | 已通过 |
| macOS Developer ID 签名与公证 | 未完成 |
| Windows x86_64 交叉构建与 PE 依赖闭包 | 已通过，仅开发包 |
| Windows 11 原生构建和 GUI 验收 | 原生自动化脚本已就绪；尚未在 Windows 11 执行和完成人工验收 |
| Linux X11/Wayland 便携包和验收 | 未完成 |
| Debug、Release、ASan/UBSan 核心测试 | 已通过 |
| 发布归档清单、SBOM、SHA-256 | 已生成并验证 |
| 对应源码归档 | 已支持生成 |
| macOS/Windows/Linux 应用图标与 Windows 版本资源 | 已补齐，可从 SVG 重建 |
| 产品名称与应用标识符清理 | 未完成；当前 bundle ID 带 `.dev` 且仅作占位 |

公开网络已有使用 “IssueTrace” 名称的问题跟踪服务；在确认命名、商标和域名策略前，不应使用该名称公开发布。当前 `io.issuetrace.desktop.dev` 也只是开发包占位符，稳定构建必须改为发布者实际控制的标识符。

因此 2.1.0 可以交付给了解限制的内部测试者，不能标记为面向公众的稳定版本。
