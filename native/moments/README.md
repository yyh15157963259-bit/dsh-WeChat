# 原生朋友圈源码覆盖层

这个目录公开本项目新增的微信朋友圈原生接入源码，包括文字发布、图片上传与图文发布、评论、点赞、表情素材、持久请求日志和严格回执核验。

它不是可直接注入的完整微信发行包。微信客户端、Windows DLL 注入器、上游 WeChat-Hook 全量源码、上游未明确授权的二进制、账号凭据和真实运行数据都不在这里。使用者必须自行取得并合法使用兼容的微信客户端与宿主 Hook。

## 适配范围

- 目标客户端版本：微信 `4.1.10.27`。
- 已锁定的 `Weixin.dll` SHA-256：
  `f487e4f56930456a25fb0d7b058c77e2dcd364e268d49bdfff4dc0e3be26ba36`
- 客户端版本、文件哈希或关键指令不匹配时，原生入口拒绝执行。
- 不保证其他微信版本可用。修改版本、偏移或协议字段都需要重新做静态校验和实机验收。

## 能力与边界

| 能力 | 源码状态 | 语义 |
| --- | --- | --- |
| 纯文字朋友圈 | 准备、预览、单次提交、原请求查询 | 提交返回不等于已发布，必须取得新服务器 ID 和匹配缓存行 |
| 图片上传 | 原图哈希、工作文件锁定、CDN 证据核验 | 上传成功不等于朋友圈发布成功 |
| 图文朋友圈 | 上传绑定、准备、单次提交、严格响应解析 | 编译开关默认关闭；开启条件见 [BUILDING.md](BUILDING.md) |
| 评论读取与定向回复 | 原生读取、请求绑定、持久日志、同步观察 | 部分版本仍可能只得到请求侧证据 |
| 本人朋友圈顶层评论 | 单次提交和原请求查询 | 不得用重复请求代替未知结果查询 |
| 评论表情素材 | 原生素材查询、原响应绑定、本地素材登记 | 没有完成原生素材绑定时不得当作文字发送 |
| 点赞 | 状态读取、预览、单次执行、结果查询 | 已赞不重复写入；未知结果不重试 |

## 关键安全规则

- 所有写入路由都要求宿主提供 Bearer Token 校验函数。
- 账号不从源码读取。Weixin 进程必须通过
  `BIGFISH_NATIVE_WECHAT_ACCOUNT` 提供部署时账号绑定。
- 每个原请求 ID 只能进入一次原生提交；超时、断线或结果不明时只查询原请求。
- 图文发布前必须保留同一请求、同一账号、同一图片序号和同一原图 SHA-256。
- 状态日志写到宿主指定的独立目录，不写入微信安装目录。
- 图片发布还必须由宿主重新核验当前登录账号。仅检查环境变量不够。
- 测试只使用虚构账号、合成 XML/Protobuf 和临时目录，不向微信发送。

## 目录

| 路径 | 内容 |
| --- | --- |
| `src/native_sns_candidate.*` | 4.1.10.27 ABI 锚点、账号上下文、原生排队、文字模型与提交 |
| `src/native_sns_text_http.h` | 文字发布 HTTP 路由、持久日志、单次提交 |
| `src/native_sns_comments_*` | 评论读取、回复、顶层评论、同步观察和回执 |
| `src/native_sns_likes_http.h` | 点赞状态、预览、单次执行和查询 |
| `src/native_sns_images_*` | 图片上传模型、证据和上传 HTTP 接口 |
| `src/native_sns_image_publish_*` | 图文发布模型、请求绑定、提交和严格回执 |
| `src/sns_*` | 不依赖客户端进程的协议、XML、日志和回执模块 |
| `integration` | 只注册朋友圈路由的宿主接线层 |
| `tests` | 离线协议、回执、上传证据、点赞和源码脱敏检查 |

## 宿主接线

宿主在已存在且受认证保护的 `httplib::Server` 上调用：

```cpp
#include "integration/moments_routes.h"

moments_routes::Options options;
options.journal_root = L"D:\\private-state\\native-moments";
options.authorized = existingBearerCheck;
options.account_verified = existingLiveAccountBindingCheck;
moments_routes::Register(server, std::move(options));
```

具体编译参数、能力开关和健康检查见 [BUILDING.md](BUILDING.md)，HTTP 输入输出见 [API.md](API.md)。

## 许可证边界

`native/moments` 中本项目新增的源码按仓库根目录 MIT 许可发布。宿主 Hook、微信客户端、MinHook、cpp-httplib、nlohmann/json 及其他依赖继续适用各自许可证。

上游 `aixed/WeChat-Hook` 当前公开仓库未附带明确许可证。本目录只引用宿主接口约定，不复制、打包或再许可上游实现。使用者需要自行确认宿主代码的取得和修改权利。
