# 许可证与来源

根目录 MIT 许可覆盖本项目新增或有权独立授权的代码，不覆盖下列第三方内容。

| 组件 | 来源 | 许可与范围 |
| --- | --- | --- |
| `components/qq-bridge` | Derpyu520/qq-bridge 及本项目微信适配改动 | MIT；完整通知见组件 LICENSE |
| `components/weflow-cli` | zhuobichen/weflow-cli | MIT；完整通知见组件 LICENSE |
| `packages/dsh-social-bridge-plugin` | 本项目 DSH 接入层 | MIT，依赖 `@deepseek-ai/dsh-llm` 按其原许可 |
| `scripts`、`tools`、`public` 中本项目新增代码 | 本项目 | 根目录 MIT |
| `native/moments` 中本项目新增代码 | 本项目 | 根目录 MIT；不含上游宿主实现、客户端或第三方二进制 |
| DSH 与 `@deepseek-ai/*` | DeepSeek Harness | MIT 或各包原许可 |
| 微信客户端与完整微信 Hook 宿主 | 独立第三方 | 不在本仓库分发；按各自许可单独取得 |
| 模型服务、TTS、搜索、图片和媒体依赖 | 各自服务或包 | 按各自条款和许可 |

## 未包含内容

- 微信客户端及其 DLL、安装包、数据库。
- 未明确授权的 WeChat Hook 源码或二进制。
- DSH 安装包。
- 真实账号配置、wxid、群 ID、聊天、日志、令牌、人格成品和媒体缓存。
- 未经核验授权的字体、图标、人物图片或其他素材。

## 上游致谢

- WeChatAgent：<https://github.com/sourcepro5/WeChatAgent>
- WeChat-Hook host compatibility reference：<https://github.com/aixed/WeChat-Hook>
- qq-bridge：<https://github.com/Derpyu520/qq-bridge>
- weflow-cli：<https://github.com/zhuobichen/weflow-cli>
- DeepSeek Harness：<https://github.com/deepseek-ai/deepseek-harness>

本文件不是对第三方再分发权的法律认证。使用者需要自行确认其取得的客户端、发送组件、模型服务和素材的授权。
