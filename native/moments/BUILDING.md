# 构建与接入

## 前置条件

- Windows 10/11 x64。
- Visual Studio 2022 或更新版本，安装“使用 C++ 的桌面开发”和 Windows SDK。
- 一份有权使用、且与微信 `4.1.10.27` 匹配的宿主 WeChat-Hook 工作区。
- 宿主工作区提供 `httplib.h`、`json.hpp`、MinHook 和现有 DLL 生命周期。
- 微信 `Weixin.dll` 的 SHA-256 必须为
  `f487e4f56930456a25fb0d7b058c77e2dcd364e268d49bdfff4dc0e3be26ba36`。

本目录不提供宿主 Hook，也不提供微信客户端、注入器或可执行发行包。

## 编译单元

把整个 `native/moments` 放进宿主源码树，并：

1. 将 `src` 加入头文件搜索路径。
2. 把 `src/native_sns_candidate.cpp` 和 `integration/moments_routes.cpp` 加入 x64 Release 项目。
3. 按需定义以下编译开关：

```text
SNS_NATIVE_ENABLE_SUBMIT=1
SNS_NATIVE_ENABLE_IMAGE_UPLOAD=1
SNS_NATIVE_ENABLE_IMAGE_PUBLISH=0
```

- `SNS_NATIVE_ENABLE_SUBMIT=0` 时只能准备文字预览，不能提交。
- `SNS_NATIVE_ENABLE_IMAGE_UPLOAD=0` 时只能准备图片对象，不能上传。
- `SNS_NATIVE_ENABLE_IMAGE_PUBLISH=0` 时图文发布路由会拒绝写入。
- 只有对应能力已经通过实机验收后，才允许把开关改为 `1`。

编译参数至少需要：

```text
/std:c++20 /EHsc /utf-8 /D_WINDOWS /D_USRDLL
```

并链接：

```text
bcrypt.lib version.lib psapi.lib gdiplus.lib
```

## 部署账号绑定

源码不保存实际账号。启动微信宿主进程前设置：

```powershell
$env:BIGFISH_NATIVE_WECHAT_ACCOUNT = '<实际 wxid，仅保存在本机运行环境>'
```

微信进程必须继承该环境变量。缺失或格式不合法时，朋友圈写入接口会拒绝请求。

`moments_routes::Options::account_verified` 不能简单返回 `true`。宿主应实时核对：

- 当前绑定的是哪个微信数据库进程；
- 数据库目录对应哪个账号；
- 该账号是否等于 `BIGFISH_NATIVE_WECHAT_ACCOUNT`；
- 微信版本和已加载模块是否仍匹配。

## 注册路由

在宿主已有 HTTP 服务完成 Bearer Token 初始化之后注册：

```cpp
#include "integration/moments_routes.h"

moments_routes::Options options;
options.journal_root = L"D:\\private-state\\native-moments";
options.authorized = [token](const auto& request, auto& response) {
    return verifyLocalBearerToken(token, request, response);
};
options.account_verified = [] {
    return currentWeixinProcessIsConfiguredAccount();
};
moments_routes::Register(server, std::move(options));
```

`journal_root` 应位于私有状态目录，不应放在微信安装目录或公开仓库中。

## 健康信息

宿主可调用：

```cpp
const auto capabilities = moments_routes::CapabilitiesJson();
```

把返回值解析成 JSON 后合并到现有 `/WeChatAgent/health`。能力字段只表示路由已编译和模型已提供，不表示真实发布成功。

## 离线检查

源码脱敏和路由清单检查：

```powershell
python native/moments/tests/verify-source.py
```

测试使用宿主提供的 `httplib.h`、`json.hpp` 和 MinHook 头文件；测试中的账号、XML、Protobuf、CDN URL 和服务器 ID 均为虚构数据。

## 实机验收顺序

1. 只注册只读或准备接口，确认版本哈希、账号绑定和预览内容。
2. 在测试账号中准备一次纯文字请求，先运行 `--check-state`，再决定是否提交。
3. 核对新服务器 ID、账号、正文、可见范围和完整缓存行。
4. 图片先验证原图 SHA-256、上传绑定和保持对象，再开启图文提交。
5. 每次超时或异常都保留原请求；只查询同一请求，不重新生成 ID。

不要把模拟成功、Hook accepted、上传完成、页面可见或单次实机成功宣传成所有账号和所有版本均可稳定运行。
