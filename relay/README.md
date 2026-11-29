# IssueTrace Relay

Relay 是独立的团队事件箱。它提供团队 Web、JSON API 和 CLI，同一个事件可以由多位成员接力处理。每次状态变更和进展跟随事件写入 SQLite，记录操作者、服务时间与版本。个人 Desk 工作区继续保存在个人设备上。

## 运行

0.1.0 已有 Ubuntu 24.04 的 x86_64 和 arm64 预发布包。0.1.1 构建矩阵增加 Windows 11 x64 和 macOS Apple Silicon，目标系统见[发布检查清单](../docs/release-checklist.md)。单个服务实例对应一个团队。

| 运行平台 | 服务运行依赖 |
|---|---|
| Ubuntu 24.04 x86_64 / arm64 | 系统 SQLite 与 OpenSSL 3 |
| macOS Apple Silicon | 系统 SQLite 和 CommonCrypto |
| Windows 11 x64 | 系统 UCRT 和 CNG，SQLite 编译进可执行文件 |

CLI 使用 Python 3.8+。仅启动服务和使用 Web 界面时，Python 可选。

1. 解压对应架构的包。另选一个持久化目录存放成员配置和数据库。
2. 复制包里的 `config.example.json`，按团队实际情况填写成员和队列。每位成员或助手使用独立令牌。用下列命令生成令牌及其哈希，配置文件只保存哈希。成员应使用稳定的 ID，历史操作也以 ID 追溯。

   ```sh
   token="$(openssl rand -hex 32)"
   printf '%s\n' "$token"
   printf '%s' "$token" | openssl dgst -sha256
   unset token
   ```

3. 从解压目录启动。以下示例假设 `/srv/issuetrace-relay` 已由服务用户创建并限制为该用户可访问。

   ```sh
   ./bin/issuetrace-relay /srv/issuetrace-relay/relay.sqlite3 \
     /srv/issuetrace-relay/members.json ./share/issuetrace-relay 8400
   ```

   Windows 可从解压目录用 PowerShell 启动。提前创建 `C:\RelayData` 并放入 `members.json`，限制数据目录的访问权限。

   ```powershell
   .\bin\issuetrace-relay.exe C:\RelayData\relay.sqlite3 C:\RelayData\members.json .\share\issuetrace-relay 8400
   ```

4. 在服务机器访问 `http://127.0.0.1:8400`，用成员令牌进入。团队访问时，在同一台机器用 HTTPS 反向代理连接该端口。例如用 Caddy 将团队域名代理到 `127.0.0.1:8400`。浏览器刷新后需要重新输入令牌。更新成员或撤销令牌后重启服务使配置生效。

备份时使用 SQLite 的在线备份命令，例如 `sqlite3 relay.sqlite3 '.backup relay-backup.sqlite3'`，并单独保存成员配置。升级时停机、备份，解压新版到新目录，用原数据库和配置重新启动。

## 处理事件

- 用户提交标题、描述、队列和标签。已认证成员可以查看团队事件。任一人工成员可认领没有定向邀请的待处理事件。
- 当前处理人记录进展、阶段实际耗时和下次更新时间。邀请其他成员接手后，原处理人继续负责，接手人接受时才结束原阶段。每个阶段保留开始时间、结束时间与实际耗时。
- 当前处理人填写结论后结案。事件详情提供完整的阶段与操作历史。列表可按状态和跟催筛选。待认领满 24 小时、当前处理阶段到达更新期限或处理中邀请逾期时会出现在跟催结果里。
- 助手可以查询已配置的队列描述和成员，提交事件，并对自己提交的待处理事件发定向邀请。需要由人主动交给助手，助手接受后才有该阶段的进展、移交和结案权限。助手无法直接认领池中事件。

## CLI

先设置 `ISSUETRACE_RELAY_TOKEN`。配置 `ISSUETRACE_RELAY_URL` 可连接团队 HTTPS 地址。命令返回 JSON。每次编辑先读当前 `revision`。遇到 HTTP 409 时重新读取事件再决定下一步。
在 Windows 上使用 `py -3 .\bin\issuetrace-relay-cli` 作为命令入口。

```sh
./bin/issuetrace-relay-cli context
./bin/issuetrace-relay-cli submit --title "退款回调超时" --queue payments --tag 回调
./bin/issuetrace-relay-cli show 1
printf '%s' '{"type":"claim","revision":0,"checkpointMinutes":120}' |
  ./bin/issuetrace-relay-cli act 1
printf '%s' '{"type":"progress","revision":1,"text":"已确认回调超时"}' |
  ./bin/issuetrace-relay-cli act 1
./bin/issuetrace-relay-cli list --followup
```

API 的成员与队列查询是 `GET /api/v1/context`。事件列表、创建和详情使用 `GET/POST /api/v1/events` 与 `GET /api/v1/events/{id}`。处理操作使用 `POST /api/v1/events/{id}/actions`，传入 `type` 与当前 `revision`。列表返回 `nextBefore` 时可用 `?before=...` 加载下一页。

| 操作 | 所需额外字段 |
|---|---|
| `claim`、`accept`、`checkpoint` | `checkpointMinutes` |
| `propose` | `recipient`、`offerMinutes` |
| `cancelOffer` | 无 |
| `progress`、`complete` | `text` |
| `effort` | `minutes` |
| `return` | `queue` |

## 构建和打包

源码构建需要 CMake 3.24+ 和 C++20。Linux 同时需要 SQLite 和 OpenSSL 3 开发库。Windows 使用 MSYS2 UCRT64 的 MinGW-w64，CMake 下载并校验固定的 SQLite 源码。macOS 使用系统 SDK。HTTP 和 JSON 依赖由 CMake 下载并校验固定版本。Relay 代码采用 GPL-3.0-or-later，cpp-httplib 和 nlohmann/json 的 MIT 声明随包分发。

```sh
cmake -S relay -B build/relay -DCMAKE_BUILD_TYPE=Release
cmake --build build/relay --parallel
ctest --test-dir build/relay --output-on-failure
bash relay/package.sh build/relay
```

本地运行包和校验文件位于 `build/relay/artifacts/`。Windows 下从 UCRT64 终端执行构建与打包命令。GitHub 的 **Relay packages and release** 针对 Windows x64、Linux x64/arm64 和 macOS arm64 运行构建、测试与解包冒烟。单独推送与 Relay CMake 版本相符的 `relay-v*` 标签后，工作流创建 Relay 预发布草稿。

当前使用自托管令牌和单团队实例。组织 SSO、队列级访问权限、团队附件、Desk 双向联动，以及基于知识库的 AI 语义分流仍待接入。
