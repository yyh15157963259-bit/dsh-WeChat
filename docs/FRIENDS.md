# 好友申请与开放聊天

本目录发布的是主机接入层。定制 4.1.10.27 环境已取得一次真实通过的服务器和联系人双证明。公开配置默认关闭；新申请的持续自动运行及其他版本仍需独立验证。模拟检查与接口存在都不能代替真实好友通过。

## 两种独立设置

`wechat.whitelist.mode` 支持 `none`、`explicit`、`all`。将其设为 `all` 只开放普通会话，不改变主人身份、私人上下文或文件/命令授权。

自动通过由 `wechat.friend_requests` 控制。参考 `examples/friend-access.example.json`，在本机配置实际账号和启用时刻后再开启。`enabled_since` 是启用时的 Unix 秒时间戳，防止重放历史申请。设 `auto_accept=false` 可停止提交，原记录保留。

## 数据与身份

`wechat_friend_inbox.py` 使用选定账号的只读 SQLCipher 连接，读取 `general/general.db` 的 `FMessageTable`。限定接收方向与好友申请类型，选择每个申请人的最新记录，并核对正常好友标志。

普通 `user_name_` 用于联系人证明；`encrypt_user_name_` 用于原生验证请求，必须保持完整 `v3_...@stranger` 值；`ticket_` 保持原申请的 `v4` 票据。不能用普通联系人账号代替验证名。公开示例均为虚构占位值。

申请稳定 ID 为 64 位 SHA-256。`nativeRequestIdFor()` 为同一申请生成独立、稳定的 32 位原生操作 ID。日志同时保留两者。重启或返回不明后只能查询原请求，不能重新提交。

## 本机原生提供者契约

以下接口需由使用者有权使用、与微信版本匹配的原生组件提供。本仓库不分发该组件。

- `GET /WeChatAgent/friends/capabilities`：返回 `ready` 和 `operation=accept_incoming_only`。
- `POST /WeChatAgent/friends/accept`：接收 32 位 `requestId`、`expectedAccount`、完整加密验证名 `username`、`ticket`、`scene`。
- `POST /WeChatAgent/friends/result`：按同一原生操作 ID 和绑定账号只读查询。

接口必须只监听回环地址、验证本机访问令牌、绑定真实账号与原始申请、在分派前持久化一次性保留。不得将接口排队、函数返回或临时本地联系人条目作为服务器通过证明。

原生结果应提供原 RPC 对应的 `transportType`、`transportCode`、`serverRet`、`stockSuccess`、`opcode=3`、实际调用次数和响应 SHA-256。主机确认还需要通过 Reader 查询同一实际申请人的正常好友状态。票据和原始验证名不写入操作日志。

## 状态

- `reserved`：已记录操作保留，不表示已通过。
- `awaiting_contact`：原服务器响应成功，等待独立联系人证明。
- `confirmed`：服务器响应与正常好友联系人证明均匹配。
- `server_rejected`：原服务器明确拒绝，保留返回码，不自动重提。
- `uncertain`：结果未知，只查询原请求。

当前定制环境已确认一次真实通过；历史明确拒绝记录保留，不自动重发。账号安全验证由账号本人完成，不以重发请求代替验证。

## 检查

```sh
node --test tests/friends.test.mjs
python tests/test_friend_inbox.py
npm run check
```

检查覆盖编号转换、完整验证名、一次性保留、重启查询、拒绝区分、停止开关、实际申请筛选、联系人刷新及分页前回复解析。所有测试使用虚构数据，不连接真实账号或向微信提交。

自动社交只接待普通联系人与群聊：微信团队、服务通知、文件传输助手、保留服务号及 `gh_` 公众号不会进入自动回复。输入、发送、主动目标和重启恢复均有对应检查，显示昵称不作为系统身份判定依据。
