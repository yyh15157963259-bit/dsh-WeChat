# 安装说明

## 前置条件

- Windows 10/11 x64。
- 一份你已经合法拥有并能正常登录的微信客户端。
- 与微信版本匹配、且你有权使用的发送组件。
- 单独安装并登录的 DSH。
- 可用的模型提供方。
- Python 3.12 或兼容版本，以及项目所需的媒体依赖。

微信客户端、Hook 二进制、DSH 和模型凭据不由本仓库提供。

## 覆盖层部署

本仓库是定制覆盖层。将它合并到兼容的 WeChatAgent 源码/工作区时，先备份原有 `components/`、`packages/` 和 `scripts/`，再合并同名文件。不要直接覆盖正在运行的目录；先停止服务。

建议顺序：

1. 备份工作区和配置。
2. 合并 `components/qq-bridge`。
3. 合并 `packages/dsh-social-bridge-plugin`。
4. 合并 `scripts` 与 `tools`。
5. 复制示例配置并填写本地值。
6. 安装 DSH 插件依赖。
7. 启动测试环境。

## 配置

至少生成以下私有文件：

- `config/wechatagent.json`
- `state/bridge-config.json`
- `state/wechat-io-config.json`
- `state/social-dsh-token.txt`
- `state/hook/native-token.txt`
- `config/owner-task-intents.json`（如启用主人任务）
- `state/moments-comments.json`（如启用朋友圈评论）

示例只保留结构，不包含账号、wxid、群 ID 或路径。

## 第一步验证

先在自己的专用测试好友会话中验证。文件传输助手默认被自动社交过滤：

1. Reader 能读取当前账号和会话。
2. DSH 健康检查通过。
3. 文本发送取得服务器 ID 或数据库回执。
4. 图片、语音和表情按实际版本逐项验证。
5. 进程重启后，未完成请求显示为 `uncertain`，且没有自动重发。

## 扩大范围

确认上述步骤后再添加一个联系人或群。每增加一种发送类型或扩大一个聊天范围，都应重新核对白名单、上下文隔离和回执。
