# 环境变量

## 基础路径

| 变量 | 用途 |
| --- | --- |
| `WECHATAGENT_ROOT` | 当前 WeChatAgent 工作区根目录 |
| `WECHATAGENT_STATE` | 状态目录，默认 `$WECHATAGENT_ROOT/state` |
| `BIGFISH_ROOT` | 可选的大肥鱼社交资料根目录 |

## 微信与 Hook

| 变量 | 用途 |
| --- | --- |
| `WECHAT_HOOK_URL` | 本机 Hook HTTP 地址 |
| `WECHAT_HOOK_TOKEN_FILE` | Hook 令牌文件 |
| `WECHAT_OWNER_WXID` | 已验证主人的 wxid |
| `WECHAT_OWNER_NAME` | 主人显示名 |
| `WECHAT_TARGET` | 直接发送工具的默认目标 |
| `BIGFISH_WECHAT_WXID` | 用于朋友圈发布校验的当前账号 wxid |

## DSH

| 变量 | 用途 |
| --- | --- |
| `SOCIAL_DSH_TOKEN` | 微信桥接与 DSH 插件之间的本机令牌 |

## 记忆与社会资料

| 变量 | 用途 |
| --- | --- |
| `BIGFISH_ASSISTANT_NAME` | 历史与提示词里的助手显示名 |
| `BIGFISH_DIARY_INDEX` | 可选日记索引文件；留空则关闭 |
| `BIGFISH_DRAWER_DIR` | 联系人映射与印象资料目录 |
| `BIGFISH_WECHAT_IDS_FILE` | wxid/数字联系人映射 |
| `BIGFISH_IMPRESSIONS_FILE` | 联系人印象初始数据 |
| `BIGFISH_AFFINITY_FILE` | 好感度初始数据 |

## 媒体与朋友圈

| 变量 | 用途 |
| --- | --- |
| `BIGFISH_PYTHON` | 朋友圈读取使用的 Python |
| `BIGFISH_TOOL_DIR` | 辅助工具目录 |
| `BIGFISH_SNS_TOOL` | 朋友圈读取脚本 |
| `BIGFISH_SNS_PUBLISHER` | 朋友圈发布脚本 |
| `BIGFISH_SNS_STATE` | 朋友圈请求状态目录 |
| `BIGFISH_MOMENTS_DRAFT_DIR` | 朋友圈草稿目录 |
| `BIGFISH_STATE_DIR` | 朋友圈发布策略与冷却数据目录 |
| `BIGFISH_FFMPEG` | FFmpeg/FFprobe 所在工具路径 |

## 语音

| 变量 | 用途 |
| --- | --- |
| `BIGFISH_TTS_BASE` | TTS HTTP 服务基础地址 |
| `BIGFISH_VOICE_REF_AUDIO` | 参考音频 WAV |
| `BIGFISH_VOICE_DEPS` | 语音编码依赖目录 |

## 写入锁

| 变量 | 用途 |
| --- | --- |
| `WECHAT_ACCOUNT_WRITE_LOCK` | 账号级写锁文件路径 |

不要把真实值提交到 Git、日志、截图或公开 issue。
