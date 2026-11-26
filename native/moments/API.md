# 朋友圈原生 HTTP 接口

所有接口只应绑定 `127.0.0.1` 或 `localhost`，并要求宿主提供的 Bearer Token。以下只描述请求事实，不表示相应能力已在所有账号和版本上验收。

## 文字朋友圈

### `POST /SnsNativeText/prepare`

```json
{
  "requestId": "32 位小写十六进制",
  "expectedAccount": "当前部署账号",
  "text": "1 到 2000 个 UTF-8 字节",
  "audience": "public"
}
```

创建不可变准备记录并生成原生文字模型。不会调用发送。

### `POST /SnsNativeText/submit`

读取已经落盘的原请求，重新校验内容、hash、clientId 和预览后，最多提交一次。

### `GET /SnsNativeText/{requestId}`

查询同一请求。超时或结果不明时只能调用此接口，不创建新请求。

## 评论

| 路由 | 用途 |
| --- | --- |
| `POST /WeChatAgent/Sns/comments/read` | 实时读取指定朋友圈的评论 |
| `POST /WeChatAgent/Sns/comments/create` | 新增本人朋友圈顶层评论，必须使用原准备请求 |
| `POST /WeChatAgent/Sns/comments/reply` | 定向回复指定评论 |
| `POST /WeChatAgent/Sns/comments/result` | 查询原评论请求 |

正文最多 800 UTF-8 字节。评论表情必须通过素材绑定接口取得 `nativeCommentMaterialRef`，不能用聊天表情 ID 冒充。

## 点赞

| 路由 | 用途 |
| --- | --- |
| `POST /WeChatAgent/Sns/likes/status` | 只读当前点赞状态 |
| `POST /WeChatAgent/Sns/likes/create` | 对一个已准备请求最多执行一次点赞 |
| `POST /WeChatAgent/Sns/likes/result` | 查询原点赞请求 |

## 图片上传

| 路由 | 用途 |
| --- | --- |
| `POST /WeChatAgent/Sns/images/prepare` | 准备图片对象，不上传 |
| `POST /WeChatAgent/Sns/images/upload` | 对一个已预留请求执行上传 |
| `POST /WeChatAgent/Sns/images/upload-result` | 查询原上传请求 |

输入必须提供绝对值路径、原图 SHA-256、字节数、图片序号和图片总数。路径必须是宿主允许的图库原图或受控输出目录。

## 图文发布

### `POST /WeChatAgent/Sns/images/publish`

```json
{
  "requestId": "32 位小写十六进制",
  "expectedAccount": "当前部署账号",
  "text": "正文",
  "audience": "public",
  "digest": "64 位小写十六进制",
  "media": [
    {
      "uploadRef": "已完成上传的引用",
      "sha256": "原图 SHA-256",
      "buffer": {"url": "https://...", "type": 1},
      "thumbs": [{"url": "https://...", "type": 1}]
    }
  ]
}
```

接口会重新核验每个上传证据和原图绑定。先落盘 admission，再排队；结果不明时只调用：

### `POST /WeChatAgent/Sns/images/result`

查询同一发布请求。严格回执验证会核对账号、请求、clientId、正文、可见范围、媒体顺序、原图哈希和服务器返回。

## 评论表情素材

| 路由 | 用途 |
| --- | --- |
| `POST /WeChatAgent/Sns/emoji/resolve` | 按原始请求查询评论表情素材 |
| `POST /WeChatAgent/Sns/emoji/resolve-result` | 查询原素材请求 |
| `POST /WeChatAgent/Sns/emoji/bind-original` | 把真实本地素材绑定到原响应 |

素材接口只返回评论可用引用，不会自动收藏或发送。

## 通用错误语义

- `2xx`：仅表示该 HTTP 阶段完成，必须继续核对返回中的确认字段。
- `202`：已准备、已预留或仍在处理中；保留原请求。
- `409`：绑定冲突、日志不可用或原始请求只能查询。
- 结果不确定、超时、连接中断：不得自动重复 POST。
- `publishAccepted`、`confirmed`、`publicationObserved` 和真实服务器 ID 是不同层级，不能互换。
