# IssueTrace 版本与发布指南

## 两个版本线

| 产品 | 本次目标 | 标签 | 唯一版本定义 |
|---|---|---|---|
| Desk | 3.1.0 | `v3.1.0` | 根目录 `CMakeLists.txt` |
| Relay | 1.0.0 | `relay-v1.0.0` | `relay/CMakeLists.txt` |

按[语义化版本规范](https://semver.org/lang/zh-CN/)，`0.1.0` 属于初始开发阶段，公共接口可以调整。`1.0.0` 是首次确定公共接口兼容性承诺的版本。此后向后兼容的修复增加第三位，兼容的新能力增加第二位，不兼容的公共接口变更增加第一位。发布过的版本不重新指向其他提交。

Desk 3.1.0 在 3.0.0 基础上增加事件结论筛选，兼容现有工作区。Relay 从 0.4.3 进入首个正式接口基线。版本号、GitHub 草稿、预发布标记和正式验收相互独立。即使程序显示 1.0.0，草稿也不等于已经公开发布。

- Desk 关注已记录的本地 CLI、API v1、材料导入导出与工作区迁移。内部 SQLite 表不作为第三方写入接口。
- Relay 关注已记录的 HTTP API v1、认证、接力规则、材料协议和配置初始化。数据库格式有独立版本，禁止用旧程序强开迁移后的库。
- 两端通过 `/api/v1/capabilities` 核对实际能力。产品版本可以独立增加，不要用两个版本号是否相同判断兼容性。

## 从 GitHub 网页创建草稿

1. 确认改动已提交到远程 `main`，包括 `.github/workflows/release.yml`、两个产品工作流、`.github/ensure-release-tag.sh`、`.github/draft-release.sh` 和所有新增源码、手册及脚本。手动工作流需在默认分支上存在。
2. 打开 [IssueTrace release drafts](https://github.com/MengdlMole/IssueTrace/actions/workflows/release.yml)，点击 **Run workflow**，选 `main`。
3. 选择 `both`、`desk` 或 `relay`，再点 **Run workflow**。两条产品线独立运行。只发布其中一端时选择该产品，避免复用另一端已发布的版本号。
4. 查看每个产品的 Windows x86_64、macOS arm64、Linux x86_64、Linux arm64 作业。每个产品应有四份运行包、一份源码包及五份 SHA-256 文件。工作流验证通过后，才为该产品创建或核对标签，并创建预发布草稿。
5. 进入 [Releases](https://github.com/MengdlMole/IssueTrace/releases)，分别核对标签、提交、说明和十个附件。完成[发布验收](release-checklist.md)后再决定是否正式发布。工作流不自动公开发布。

## 用 GitHub CLI 触发

在已登录且有仓库操作权限的终端中执行。以下三条只选一条，第一次建议用网页核对目标分支和产品。

同时创建两份草稿

```bash
gh workflow run release.yml --repo MengdlMole/IssueTrace --ref main -f product=both
```

只创建 Desk 草稿

```bash
gh workflow run release.yml --repo MengdlMole/IssueTrace --ref main -f product=desk
```

只创建 Relay 草稿

```bash
gh workflow run release.yml --repo MengdlMole/IssueTrace --ref main -f product=relay
```

查看最近运行和已有发布

```bash
gh run list --repo MengdlMole/IssueTrace --workflow release.yml --limit 5
gh release list --repo MengdlMole/IssueTrace --limit 10
```

## 其他入口与失败处理

同版本需要重新打包时，保留原有公开标签和下载。可直接推送与 CMake 版本匹配的新修订标签（例如 `v3.1.0-r2`）触发完整构建。若要复用产物，先在 main 上以 `ci: verify Desk packages` 开头的提交触发验证。全部成功后，以 `release: assemble Desk v3.1.0-r2 from run 50623398449` 这样的提交标题引用对应运行号。工作流核对来源、版本及打包结果，使用已验证的产物和独立修订标签创建草稿。修订标签不改变软件版本，已安装同版本的用户需要手动解压到新目录。

单独手动运行 `portable-release.yml` 或 `relay-ci.yml` 只做构建验证，结果在当前运行的 Artifacts。直接推送与 CMake 版本匹配的产品标签仍可触发对应草稿流程。不要为同一次发布同时使用标签推送和统一入口。

| 情况 | 如何处理 |
|---|---|
| 找不到 Run workflow | 检查默认分支上是否已有工作流、Actions 是否启用、当前账号是否有写入权限。 |
| 标签指向其他提交 | 保留旧标签。选新版本号，修改对应 CMake 和手册示例，再提交到 main。 |
| 编译或测试失败 | 先看首个失败步骤。CTest 失败日志可在 Artifacts 中查找 `ctest-desk-*` 或 `ctest-relay-*`。 |
| 一端成功，另一端失败 | 已成功的一端保留草稿。只重试失败的一端，核对原运行的提交与版本号。 |
| 标签创建失败或返回 403 | 检查仓库及组织的 Actions 权限、标签保护和规则集。工作流通过 GitHub 自带令牌访问本仓库，不需要把个人密钥写入 YAML。 |
| 上传中断 | 同标签、同提交且已有附件摘要一致时，只补缺少的文件。已发布、未完成上传或摘要冲突时停止，由维护者核对。重新编译不保证二进制完全一致，优先重试失败的发布作业。 |

参考 [GitHub 手动运行工作流](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/manually-run-a-workflow)。
