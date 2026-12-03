# 短信转发功能设计方案

状态：设计草案，暂未实施  
适用固件：ESP32-C3 / ML307A，ESP-IDF 5.5.4  
更新日期：2026-12-02

本文只描述设计，不包含代码改动。目标是把“收到一条来信后，自动把它送到另一个地方”做成可配置、可重试、可排查的功能，同时不破坏现有的单 UART、单写者和本地优先架构。

## 1. 背景

当前固件已经具备短信转发所需的绝大部分底层能力：

| 已有能力 | 位置 | 对转发的意义 |
| --- | --- | --- |
| 来信接收、PDU 解码、长短信组装 | `firmware/components/modem/modem_probe.c`、`firmware/components/sms/pdu.c` | 转发只消费“已完成”的来信，不需要重新解析 PDU |
| 来信落盘与幂等去重 | `firmware/components/mailbox/mailbox.c` 的 `mailbox_receive()` | 是唯一来信入口，适合挂接事件 |
| LittleFS 追加日志、CRC、压缩 | `firmware/components/storage/records.c` | 可新增转发任务记录类型，复用断电恢复 |
| 发件队列、分片、SIM 绑定 | `mailbox_enqueue()`、`firmware/components/sms/send_part.c` | 短信转短信动作可直接复用 |
| Wi-Fi / 蜂窝 HTTPS | `firmware/components/cloud_sync/cloud_client.c`、`cellular_https.c` | Webhook 可复用 TLS 和蜂窝链路 |
| 定时任务 | `firmware/components/scheduler/scheduler.c` | 可参考其“规则 + 执行记录 + 重试”的实现方式 |
| Web 管理页和 API | `firmware/components/web/gateway_web.c`、`webui/src/app.js` | 转发规则和投递记录有现成的页面框架 |

目前没有“转发”代码。`cloud_sync` 只把来信上传到 Cloudflare Worker/D1，属于云端历史，不是第三方转发。

## 2. 先区分三种“转发”

| 类型 | 出口 | 实现位置 | 依赖 | 典型延迟 | 主要代价 |
| --- | --- | --- | --- | --- | --- |
| 短信转短信 | 另一个手机号 | 板端，复用发件队列 | SIM 能发短信 | 秒级 | 每条计费；有环路风险 |
| 短信转 Webhook | HTTPS / 局域网服务 | 板端或云端 Worker | Wi-Fi/蜂窝、目标服务 | 1～5 秒 | 正文和验证码会离开设备 |
| 短信转云端历史 | Cloudflare D1 | 已有 `cloud_sync` | Cloudflare | 秒级 | 已实现，不属于本方案 |

本方案建议把“转发”抽象成统一的规则模型：

```text
来信事件 → 规则匹配 → 投递任务 → 出口（Webhook / 短信）
```

第一版只实现一个出口，避免同时引入“外发 HTTPS + 短信计费 + 云端配置”三类问题。

## 3. 需求边界

### 3.1 目标

- 管理员可在网页上创建、编辑、启停、删除转发规则。
- 支持按发件人和正文关键字筛选，条件之间为 AND。
- 只转发完整来信；长短信收齐后只转发一次。
- Webhook 出口使用 HTTPS POST JSON，支持可选的 HMAC-SHA256 签名。
- 支持短信转短信出口，复用现有发件队列和发件箱结果。
- 投递失败可自动重试；网页可查看每次尝试的状态、HTTP 状态和错误原因。
- 重启、断网、恢复网络后，已受理的投递任务不丢失。
- 删除来信时，取消尚未开始的转发；已发出的请求无法撤回。
- 保持模组任务独占 UART，转发任务不直接读写串口。

### 3.2 非目标

- 不做正则表达式匹配。MCU 资源和误配成本不划算，第一版用“包含”即可。
- 不做任意 HTTP 方法、任意请求头、任意请求体模板。第一版固定 `POST` + JSON。
- 不在 MCU 上直接实现 SMTP 邮件发送。邮件通过 Webhook 中转服务或云端 Worker 实现。
- 不保证 exactly-once。Webhook 采用 at-least-once + `Idempotency-Key`，接收端负责去重。
- 不做群发、多收件人、附件、图片或 MMS。
- 不长期保存转发正文副本。投递任务只存消息引用和状态，正文仍来自收件记录。

## 4. 方案对比

### 4.1 板端 Webhook 规则

在设备上保存规则，收到完整来信后直接向目标 URL 发 HTTPS POST。

优点：

- 本地优先，不依赖 Cloudflare Worker；局域网自建服务可用。
- 规则、密钥、投递记录都在设备上，适合现场排查。
- 后续可自然扩展短信转短信动作。
- 不经过第三方云，短信正文只发给管理员配置的目标。

缺点：

- 要占固件 Flash、NVS 和投递队列空间。
- 蜂窝网络下的自定义 Webhook 需要改造现有 `cellular_https.c`。
- 设备重启或请求超时可能造成重复投递，需要接收端幂等。

估算：P1 规则版 3～5 人日。

### 4.2 云端 Worker 通知

沿用现有 `cloud_sync`：设备把来信上传到 D1，Worker 在入库后触发通知。

优点：

- 固件零改动或接近零改动，升级风险最低。
- 复用 D1、设备鉴权和 Cloudflare 的重试/定时能力。
- 可在云端方便地接 Telegram、Bark、企业微信、邮件、Slack 等。
- 蜂窝同步已经可用，不依赖板端再开一条 TLS。
- 便于以后做每日摘要、多管理员、多设备面板。

缺点：

- 必须先配置 Cloudflare Worker 和 D1。
- 依赖云同步链路；局域网完全离线时不可用。
- 不能做短信转短信。
- 短信正文已经进入 D1，隐私边界与纯本地转发不同。

估算：

- C0：Worker 入库后 `waitUntil` 调一个固定 Webhook，0.5～1 人日，尽力而为，无持久重试；需要把 `ExecutionContext` 传入现有的 `uploadInbox`。
- C1：D1 增加 `forward_rules` / `forward_jobs` 和 Cron 重试，2～3 人日。
- C2：再接 Telegram、Bark、邮件等适配器和规则管理页，3～5 人日。

### 4.3 板端短信转短信

在设备上把来信正文用模板重新编码，调用现有 `mailbox_enqueue()` 发到目标号码。

优点：

- 不依赖互联网，蜂窝注册后即可工作。
- 最符合传统“短信转发”的使用习惯。
- 复用现有发件队列、分片、限额和发件箱查询。

缺点：

- 每条转发都产生短信费。
- 两个网关互相转发时可能形成环路，需要显式防护。
- 正文超过 3 段时无法发送，只能失败或截断；本方案选择失败。
- 只能确认“已提交运营商”，不能保证对方手机实收。

估算：+2～3 人日。

### 4.4 建议

| 目标 | 建议先做 |
| --- | --- |
| 自己手机、微信、Telegram 收到通知 | 云端 Worker 通知（C0/C1） |
| 局域网自动化、自建 Webhook、离线可用 | 板端 Webhook 规则（P1） |
| A 卡收到短信，用 B 号发出去 | 板端短信转短信（P2） |
| 既要本地规则，又要手机推送 | 板端 P1 + 云端作为推送适配器 |

本方案后续章节以**板端规则转发**为主线，因为它是最完整、最不依赖第三方的产品形态；云端方案作为可选的快速路径保留。

## 5. 板端规则转发架构

### 5.1 数据流

```mermaid
flowchart TD
    SMS["手机来信"] --> Modem["ML307A / UART"]
    Modem --> Rx["mailbox_receive() 解码、去重、组装"]
    Rx --> Store["GW_IN 收件记录"]
    Rx --> Event["来信事件：id + content_version"]
    Event --> Fwd["forward 任务"]
    Fwd --> Match["规则匹配"]
    Match --> Job["GW_FWD 投递任务"]
    Job --> Http["Webhook POST JSON"]
    Job --> Out["mailbox_enqueue() 发件队列"]
    Http --> Log["投递状态 / 重试 / 页面记录"]
    Out --> Log
```

关键约束：

- `mailbox_receive()` 仍在模组存储任务中执行，负责落盘。
- 落盘成功后只投递一个轻量事件，不在持锁状态做规则匹配或网络请求。
- 转发任务独立运行，不持有 UART，不阻塞来信接收。
- 短信动作只调用 `mailbox_enqueue()`，由现有发件任务独占模组。
- 同一时间只允许一个出站 TLS，和云同步串行。

### 5.2 来信事件

`mailbox_receive()` 当前返回 `bool`，不暴露消息 ID 和版本。建议新增回调注册：

```c
typedef void (*gw_inbox_event_cb)(const char *id, int content_version);
void mailbox_on_incoming(gw_inbox_event_cb cb);
```

行为约定：

- 只有真正新增消息或新增分片、内容版本变化时才回调。
- 重复上报、重复片、已存在的相同 PDU 不回调。
- 回调必须在 `records_unlock()` 之后执行。
- 回调只做 `xQueueSend` 或置位标志，不做 JSON 解析、不读 Flash、不发网络请求。
- 队列满时设置 `rescan` 标志，由转发任务做一次全量补扫；投递任务 ID 是确定性的，补扫不会重复创建。
- 启动时不根据历史收件箱补建任务，只恢复已存在的 `GW_FWD`。补扫只处理 `boot == boot_id()`（本次启动后收到）的来信，避免开启规则后把旧短信全部补发。

这样可以避免 `modem` 组件依赖 `forward` 组件，避免 `forward → cloud_sync → modem` 与 `modem → forward` 形成组件循环。

### 5.3 规则模型

规则保存在 NVS，键名 `forward_v1`，单个 JSON 字符串，最多 6 条规则，总长度不超过 3800 字节（ESP-IDF NVS 单值上限约 4000 字节）。

```json
{
  "version": 1,
  "rules": [
    {
      "id": "fwd_0123456789abcdef0123456789abcdef",
      "name": "验证码转发",
      "enabled": true,
      "sender_contains": "",
      "text_contains": "验证码",
      "action": "webhook",
      "url": "https://push.example.com/sms",
      "secret": "至少16位随机串",
      "allow_http": false,
      "created": 1764650000
    }
  ]
}
```

字段说明：

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `id` | string | `fwd_` + 32 位十六进制，和现有 `sch_`、`out_` 风格一致 |
| `name` | string | 页面显示名称，1～32 字节 |
| `enabled` | bool | 停用后不再为新来信创建任务 |
| `sender_contains` | string | 发件人包含，留空不限；ASCII 按不区分大小写处理 |
| `text_contains` | string | 正文包含，留空不限；中文按原文匹配 |
| `action` | string | `webhook` 或 `sms` |
| `url` | string | Webhook 地址，≤200 字节；默认只允许 `https://` |
| `secret` | string | 可选，16～64 字节；用于 HMAC 签名，页面不回显 |
| `allow_http` | bool | 是否允许 `http://`，默认 false；仅建议可信局域网 |
| `to` | string | 短信动作的目标号码，规范化为国际格式 |
| `template` | string | 短信动作模板，≤160 字节，支持 `{sender}`、`{text}` |
| `created` | number | 规则创建时间；只对创建后收到的来信生效 |

规则校验：

- 至少有一个条件，或两个条件都为空表示“全部来信”。
- `webhook` 必须有合法 `url`；`sms` 必须有合法 `to` 和非空 `template`。
- 规则总数超过 6、总字节超过 3800、URL 非法、号码非法时返回 422。
- 保存时先写临时 JSON 再 `gw_config_write()`；NVS 写入失败返回 507，旧规则保持不变。
- 保存成功后调用 `forward_notify_config()` 唤醒转发任务，不需要重启。

### 5.4 匹配语义

对每条完整来信，按规则创建顺序逐条匹配：

1. 规则 `enabled == true`。
2. 来信 `assembly_state == "complete"`，且 `deleted != true`。
3. 如果规则和来信都有可信时间，要求 `message.created >= rule.created`，避免开启规则后补发旧收件箱；规则创建时设备尚未校时（`created == 0`）时，只匹配本次启动后收到的来信。
4. `sender_contains` 非空时，发件人必须包含该子串。
5. `text_contains` 非空时，正文必须包含该子串。
6. 全部满足则生成一个投递任务；多条规则可以同时命中。

只处理完整来信的原因：

- 长短信未收齐时正文会变化，提前转发会产生多条不完整通知。
- 收齐后 `content_version` 稳定，投递任务 ID 也稳定。
- 如果后续迟到的分片改变了正文，`content_version` 增加，会生成新的投递任务；旧版本任务在发送前检查版本不一致，标记为 `canceled`，避免发出旧内容。

### 5.5 投递任务

新增记录类型 `GW_FWD = 8`。任务只存消息引用和状态，不复制短信正文：

```json
{
  "id": "dlv_0123456789abcdef0123456789abcdef",
  "rule": "fwd_0123456789abcdef0123456789abcdef",
  "message": "0123456789abcdef0123456789abcdef",
  "version": 2,
  "state": "pending",
  "attempts": 0,
  "next_at": 0,
  "last_http": 0,
  "last_error": "",
  "outbox_id": "",
  "test": false,
  "created": 1764650000,
  "ended": 0
}
```

任务 ID 由 `rule_id + message_id + content_version` 哈希后截取 32 位十六进制生成：

```text
dlv_ + first32(hex(SHA-256(rule_id || message_id || content_version)))
```

任务 ID 固定为 36 字符，和现有记录 ID 长度一致；重启、重复事件、补扫都不会重复创建。

`test` 为 true 的任务不引用收件记录，使用固定测试内容，不参与 `MESSAGE_GONE` / `SUPERSEDED` 检查。

发送前重新读取 `GW_IN`：

- 记录不存在：标记 `canceled`，原因 `MESSAGE_GONE`。
- 记录 `deleted == true`：标记 `canceled`，原因 `MESSAGE_DELETED`。
- 记录 `content_version != job.version`：标记 `canceled`，原因 `SUPERSEDED`。
- 记录仍完整且版本一致：继续投递。

这样删除来信、来信被缓存回收、长短信补片都能得到确定行为，同时也避免在 Flash 中保存第二份正文。

### 5.6 状态机与重试

```text
pending ──> sending ──> delivered
   │            │
   │            ├──> retry ──> sending
   │            └──> failed
   └──> canceled
```

| 状态 | 含义 | 页面文案 |
| --- | --- | --- |
| `pending` | 等待网络、校时或串行队列 | 排队中 |
| `sending` | 请求已发出，等待响应 | 正在投递 |
| `retry` | 可恢复失败，等待 `next_at` | 等待重试 |
| `delivered` | Webhook 返回 2xx | 投递成功 |
| `failed` | 4xx 或超过最大尝试次数 | 投递失败 |
| `canceled` | 规则停用/删除、来信删除、版本被替代 | 已取消 |
| `queued` | 短信动作已加入发件队列 | 已加入发件队列 |

重试策略：

- 单次 HTTP 超时 8 秒。
- 最多 6 次尝试，建议间隔：30 秒、2 分钟、10 分钟、30 分钟、2 小时、6 小时。
- `429`、`503` 优先遵守 `Retry-After`，取两者较长值。
- `2xx` 成功；`3xx` 失败（禁止跟随重定向）；`408`、`425`、`429` 可重试；其他 `4xx` 永久失败；`5xx` 和网络错误可重试。
- 启动时如果存在 `sending`，改为 `retry`，因为无法证明请求是否已到达。语义是 at-least-once，接收端用 `Idempotency-Key` 去重。
- 同一任务最多 6 次；超过后置 `failed`，保留最后一次 HTTP 状态和错误码。
- 每条规则建议限制每分钟 30 条、每天 500 条；超过后任务进入 `retry`，避免短信轰炸导致 Webhook 被刷。

### 5.7 规则变更和删除

- 规则停用：不再为新来信创建任务；已有 `pending`、`retry` 任务标记 `canceled`，原因 `RULE_DISABLED`。
- 规则删除：已有未完成任务标记 `canceled`，原因 `RULE_DELETED`；已投递记录保留到清理周期。
- 规则修改 URL/密钥：已有未完成任务按新配置发送；这是“规则是当前配置”的语义，页面需要提示。
- 删除来信：路由层调用 `forward_cancel_message(message_id)`，立即把未开始任务置 `canceled`；发送中的请求无法撤回。发送前仍会检查 `deleted` 标志，作为第二道保护。

## 6. Webhook 契约

### 6.1 请求

```http
POST https://push.example.com/sms
Content-Type: application/json; charset=utf-8
User-Agent: YeeESP32C4G/1.0
X-Gateway-Event: sms.received
X-Gateway-Delivery: dlv_0123456789abcdef0123456789abcdef
X-Gateway-Device: gateway-01
X-Gateway-Timestamp: 1764650712
X-Gateway-Signature: sha256=<hex>
Idempotency-Key: dlv_0123456789abcdef0123456789abcdef
```

请求体：

```json
{
  "version": 1,
  "event": "sms.received",
  "delivery_id": "dlv_0123456789abcdef0123456789abcdef",
  "device_id": "gateway-01",
  "rule_id": "fwd_0123456789abcdef0123456789abcdef",
  "message": {
    "id": "0123456789abcdef0123456789abcdef",
    "content_version": 2,
    "sender": "+8613800138000",
    "text": "您的验证码是 123456",
    "received_at": "2026-12-02T02:05:12Z",
    "time_source": "ntp",
    "carrier_at": "2026-12-02T10:05:00+08:00",
    "parts_total": 1,
    "encoding": "GSM-7"
  }
}
```

字段约定：

- `received_at` 使用 UTC ISO 8601；设备没有可信时间时为 `null`，`time_source` 为 `unknown`。建议在无可信时间时先排队，校时后再发送。
- `carrier_at` 保留运营商短信中心时间原文，可能为空。
- `parts_total` 是长短信总片数；转发只发生在完整消息上。
- `encoding` 为 `GSM-7`、`UCS-2` 或 `PDU`。
- 测试事件使用 `event: "sms.test"`，`message` 为固定示例，不写入收件箱；测试任务写入 `GW_FWD`，带 `test: true`，页面刷新后查看结果。

### 6.2 签名

如果规则配置了 `secret`：

```text
signature = HMAC-SHA256(secret, timestamp + "." + body)
X-Gateway-Signature: sha256=<小写十六进制>
```

接收端建议：

1. 校验 `X-Gateway-Timestamp` 与当前时间偏差不超过 5 分钟。
2. 用原始请求体重新计算 HMAC。
3. 使用恒定时间比较。
4. 用 `Idempotency-Key` 去重，重复请求返回相同结果。

未配置 `secret` 时不发送 `X-Gateway-Timestamp` 和 `X-Gateway-Signature`，页面应提示“未签名，目标服务无法验证来源”。

### 6.3 响应

- 任意 `2xx` 视为成功。
- 不跟随 `3xx`；`3xx` 视为失败，错误码 `HTTP_REDIRECT`。
- 响应体最多读取 512 字节，不写入日志；只保存 HTTP 状态和错误分类。
- 响应超时 8 秒；连接失败、DNS 失败、TLS 失败分别记录。
- 不要求目标服务返回 JSON。

### 6.4 错误分类

| 错误码 | 触发条件 | 是否重试 |
| --- | --- | --- |
| `DNS_FAILED` | 域名解析失败 | 是 |
| `TLS_FAILED` | 证书、握手或时间校验失败 | 是，但需先校时 |
| `CONNECT_FAILED` | TCP 连接失败 | 是 |
| `NETWORK_TIMEOUT` | 连接或响应超时 | 是 |
| `HTTP_REDIRECT` | 3xx | 否 |
| `HTTP_4XX` | 4xx（408/425/429 除外） | 否 |
| `HTTP_429` | 限流 | 是，遵守 `Retry-After` |
| `HTTP_5XX` | 服务端错误 | 是 |
| `INVALID_RESPONSE` | 响应格式异常或超长 | 是 |
| `RULE_DISABLED` | 规则已停用 | 否 |
| `RULE_DELETED` | 规则已删除 | 否 |
| `MESSAGE_DELETED` | 来信已删除 | 否 |
| `MESSAGE_GONE` | 来信记录已被回收 | 否 |
| `SUPERSEDED` | 来信内容版本已更新 | 否 |
| `STORAGE_FULL` | 无法写入任务状态 | 是 |

## 7. 短信转短信动作

### 7.1 创建发件任务

规则动作 `sms` 时，转发任务在发送前读取来信，构造：

```text
to       = rule.to
text     = template.replace("{sender}", message.sender).replace("{text}", message.text)
owner    = "forward"
key      = delivery_id
```

然后调用：

```c
mailbox_enqueue("forward", delivery_id, body, &reply);
```

返回值处理：

- `202`：任务已受理，转发任务置 `queued`，保存 `outbox_id`，页面链接到发件箱。
- `200`：同幂等键已存在，等同受理。
- `503 SIM_NOT_READY`、`503 QUEUE_FULL`、`429`：置 `retry`，按退避重试。
- `422 SMS_TOO_LONG`、`422 UNSUPPORTED_CHARACTER`、`422 INVALID_NUMBER`：置 `failed`，保存明确原因。
- `507 STORAGE_FULL`：置 `retry`，存储恢复后继续。

### 7.2 限额

`mailbox_enqueue()` 当前对非 `admin` 的 owner 使用客户端限额（默认 3 段/分钟、30 段/24 小时）。转发是系统动作，不应和业务调用方共用这个限额。建议：

- 在 `mailbox_enqueue()` 中把 `owner == "forward"` 视为系统 owner，不扣客户端限额，只扣全局限额。
- 转发任务自身再限制每条规则每分钟 10 条、每天 200 条；超过后置 `retry`，页面提示“转发频率受限”。
- 全局发件限额仍由管理员在“系统设置 → 发送限额”维护。

### 7.3 环路保护

- 来信发件人等于规则目标号码时跳过，原因 `SENDER_IS_TARGET`。
- 正文以 `[转发]` 开头时默认跳过，原因 `FORWARD_LOOP_SUSPECTED`；规则可增加 `allow_forward_prefix` 覆盖。
- 每条规则有每分钟/每天上限。
- 页面在短信动作旁显示“每条转发都会产生短信费，两个网关互相转发可能形成环路”。

### 7.4 结果语义

短信动作的“成功”只表示已加入发件队列，不表示运营商已提交或对方已收到。页面必须区分：

- 转发任务：`queued`（已加入发件队列）
- 发件任务：`queued` / `submitted` / `failed` / `unknown`
- 送达状态：`delivered` / `unconfirmed` / `delivery_failed`

用户点击转发记录时跳转到对应发件箱任务，以发件箱为准。

## 8. API 设计

所有接口只允许管理员会话；机器 Key 继续被现有逻辑限制在 `/outbox` 相关路径，不能读取或修改转发规则。

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| `GET` | `/api/v1/forward/rules` | 规则列表，`secret` 只返回 `secret_set` |
| `POST` | `/api/v1/forward/rules` | 新建规则 |
| `PATCH` | `/api/v1/forward/rules/{id}` | 修改、启停规则 |
| `DELETE` | `/api/v1/forward/rules/{id}` | 删除规则，未完成任务取消 |
| `POST` | `/api/v1/forward/rules/{id}/test` | 创建测试任务，返回 202 和任务 ID；页面刷新查看结果 |
| `GET` | `/api/v1/forward/deliveries` | 投递记录，游标分页，可按状态筛选 |
| `POST` | `/api/v1/forward/deliveries/{id}/retry` | 手动重试失败/取消任务 |
| `GET` | `/api/v1/forward/status` | 启用规则数、待投递、今日成功、最近错误 |

### 8.1 新建规则

```json
{
  "name": "验证码转发",
  "enabled": true,
  "sender_contains": "",
  "text_contains": "验证码",
  "action": "webhook",
  "url": "https://push.example.com/sms",
  "secret": "至少16位随机串",
  "allow_http": false
}
```

响应：

```json
{
  "id": "fwd_0123456789abcdef0123456789abcdef",
  "name": "验证码转发",
  "enabled": true,
  "sender_contains": "",
  "text_contains": "验证码",
  "action": "webhook",
  "url": "https://push.example.com/sms",
  "secret_set": true,
  "allow_http": false,
  "created": 1764650000
}
```

`PATCH` 时 `secret` 留空表示保持原值；要清除密钥，使用 `"clear_secret": true`。`GET` 永远不返回密钥原文。

### 8.2 投递记录

```json
{
  "items": [
    {
      "id": "dlv_0123456789abcdef0123456789abcdef",
      "rule_id": "fwd_0123456789abcdef0123456789abcdef",
      "message_id": "0123456789abcdef0123456789abcdef",
      "sender": "+8613800138000",
      "state": "delivered",
      "attempts": 1,
      "last_http": 200,
      "last_error": "",
      "outbox_id": "",
      "created": 1764650000,
      "ended": 1764650003
    }
  ],
  "next_cursor": null
}
```

### 8.3 错误码

| 错误码 | HTTP | 说明 |
| --- | ---: | --- |
| `INVALID_INPUT` | 422 | 字段缺失、类型错误或条件非法 |
| `INVALID_URL` | 422 | URL 不是 HTTPS（或未允许 HTTP） |
| `INVALID_NUMBER` | 422 | 短信动作目标号码非法 |
| `FORWARD_RULE_FULL` | 409 | 规则数量已达上限 |
| `FORWARD_QUEUE_FULL` | 409 | 待投递任务已达上限 |
| `NOT_FOUND` | 404 | 规则或投递记录不存在 |
| `STORAGE_FULL` | 507 | NVS 或日志写入失败 |
| `NETWORK_UNAVAILABLE` | 503 | 设备忙或无法创建测试任务 |
| `AUTH_REQUIRED` | 401 | 管理员会话失效 |

## 9. 页面设计

### 9.1 导航

在现有侧边栏增加“自动转发”，位置建议在“定时短信”之后、“联系人与模板”之前。

```text
概览 · 收件箱 · 写短信 · 发件箱 · 定时短信 · 自动转发 · 联系人与模板 · 系统设置 · 操作日志 · 设备信息
```

图标使用向右箭头或转发箭头，和现有线性图标风格一致。

### 9.2 列表页

```text
┌ 自动转发 ──────────────────────────────── [刷新] [新建规则] ┐
│ 收到完整来信后，按规则发送到 Webhook 或另一个手机号。          │
│                                                              │
│ ┌ 启用规则 2 ┐ ┌ 待投递 1 ┐ ┌ 今日成功 37 ┐ ┌ 最近失败 0 ┐   │
│                                                              │
│ ┌ 验证码转发 ─────────────────────────── 已启用  [编辑] ┐    │
│ │ 条件：正文包含「验证码」                                │    │
│ │ 动作：Webhook → https://push.example.com/sms            │    │
│ │ 最近：12-02 10:05 成功 · 共 128 次                      │    │
│ └─────────────────────────────────────────────────────────┘    │
│ ┌ 家人来信 ───────────────────────────── 已停用  [编辑] ┐    │
│ │ 条件：发件人包含 +8613800138000                         │    │
│ │ 动作：转发短信 → +8613900139000                         │    │
│ └─────────────────────────────────────────────────────────┘    │
│                                                              │
│ 投递记录                                       [全部状态 ▾]  │
│ 时间      来信          规则      结果        操作            │
│ 10:05:12  张三          验证码    成功 200    —               │
│ 09:58:03  1069...       验证码    重试 2/6   [立即重试]        │
└──────────────────────────────────────────────────────────────┘
```

### 9.3 新建/编辑表单

```text
名称        [验证码转发]
触发条件
  发件人包含 [..................]  留空不限
  正文包含   [验证码............]
动作
  (•) Webhook   ( ) 转发到手机号
  URL        [https://....................]
  签名密钥   [..........................]  可选
  [ ] 允许 HTTP（仅可信局域网）
  [x] 启用
  [发送测试]  [保存]
```

选择“转发到手机号”后，表单切换为：

```text
目标号码   [+86 ....................]
内容模板   [[转发] {sender}: {text}]
分段预览   UCS-2 · 预计 2 段 · 运营商可能按段计费
[ ] 允许正文以 [转发] 开头（关闭可防环路）
```

点击“发送测试”后只创建测试任务并立即返回，不阻塞网页；几秒后刷新投递记录查看 HTTP 结果。

### 9.4 投递详情

点开一条投递记录，显示：

- 来信摘要：发件人、正文前 96 字节、收到时间、分片数。
- 规则：名称、动作、目标（Webhook 只显示主机和路径，隐藏查询串中的敏感参数）。
- 尝试记录：第几次、时间、HTTP 状态、错误码、耗时。
- 操作：立即重试、复制投递 ID、打开发件箱任务（短信动作）。
- 不显示请求正文、签名密钥、完整 URL 查询串。

### 9.5 完整管理界面

完整管理界面只增加只读摘要：

```text
自动转发：已启用 2 条 · 待投递 1 · 最近成功 10:05
```

规则的编辑、密钥和重试操作也放在完整界面；热点配网页 `/setup` 不承担转发管理。

## 10. 代码落点

| 位置 | 改动 |
| --- | --- |
| `firmware/components/mailbox/mailbox.c`、`include/mailbox.h` | 新增来信事件回调；在 `records_unlock()` 后调用；只在新增/版本变化时触发 |
| `firmware/components/forward/`（新组件） | 规则读写与校验、匹配、任务生成、投递任务、重试、状态统计 |
| `firmware/components/storage/records.c`、`include/records.h` | 新增 `GW_FWD = 8`；`apply()` 当前限制 `kind > 7`，需同步改为 8；增加 24 KiB 预算；`mailbox_collect()` 清理已结束任务 |
| `firmware/components/web/gateway_web.c` | 注册转发 API；收件箱删除成功后取消未开始任务；审计只记录路径和状态；`failure_operation()` 增加 `/forward` 分组 |
| `webui/src/app.js` | 完整管理界面增加转发摘要和规则入口 |
| `webui/src/app.js`、`webui/src/app.css` | 新增导航、列表页、表单、投递记录；复用现有 `log`、`panel`、`two`、`tag`、`empty` 样式 |
| `firmware/main/app_main.c` | 在 `gw_modem_probe_start()` 之前调用 `forward_start()`，先注册回调再启动模组 |
| `firmware/components/cloud_sync/` | 复用 `esp_http_client`、`crt_bundle_attach`；增加出站 TLS 串行锁；蜂窝 Webhook 需扩展 `cellular_https.c` |
| `docs/api/phase1.openapi.yaml` | 增加转发 API 和错误码 |
| `tests/host/` | 规则匹配、任务 ID、签名、重试分类、状态机、删除取消、长短信版本 |
| `tests/host/ui-browser.mjs` | 转发页面渲染、新建规则、测试按钮、投递记录 |
| `cloud/worker/`（可选） | 云端通知规则、D1 表、Cron 重试、Telegram/Bark/邮件适配 |

`mailbox_status()` 和 `record_capacity()` 建议增加 `forward_pending`、`forward_bytes`、`forward_budget`，供概览页和诊断页显示。

### 10.1 组件依赖

建议的依赖方向：

```text
modem ──> mailbox ──> storage
  │           │
  │           └──>（事件回调）
  │
cloud_sync ──> outbound_http ──> modem
  │
forward ──> mailbox, storage, outbound_http, cloud_sync（读取 device_id）
  │
web ──> forward
```

注意：

- `modem` 不应依赖 `forward`。来信事件通过 `mailbox` 注册回调传递，避免 `forward → cloud_sync → modem` 与 `modem → forward` 形成循环。
- `forward` 通过 `cloud_config_load()` 读取 `device_id`；没有配置时使用空字符串，Webhook 仍可发送，但接收端无法区分设备。
- 如果不想新增 `outbound_http` 组件，第一版可以让 `forward` 直接使用 `esp_http_client`，并与 `cloud_client` 共享一把全局 `outbound_lock`；第二版再抽公共组件。

### 10.2 出站并发

`cloud_sync` 和 `forward` 都可能发起 TLS。ESP32-C3 堆空间有限，两个 TLS 同时握手容易失败。要求：

- 同一时间只允许一个出站 HTTPS 请求。
- 用递归互斥锁或二值信号量保护，超时返回 `NETWORK_BUSY`，任务进入 `retry`。
- 云同步优先于转发：云同步积压时，转发任务等待，避免影响来信补传。
- 短信发送和蜂窝 HTTPS 也要串行；现有 `gw_modem_cellular_*` 的锁必须继续生效。
- 转发任务读取来信时只持锁完成 `record_get()` 和必要的状态写入；HTTP 请求、`mailbox_enqueue()`、NVS 读取都在锁外执行，避免阻塞收信和网页。

### 10.3 蜂窝 Webhook 限制

当前 `firmware/components/cloud_sync/cellular_https.c` 的 `gw_cellular_https_post()`：

- 只接受 `https://host/path`，拒绝查询串和 fragment。
- 固定发送 `Authorization` 和 `Content-Type`，不能加自定义签名头。
- 使用 mbedtls 自定义 socket，和 `esp_http_client` 是两条路径。

因此第一版建议：

- Webhook 只在 Wi-Fi 有 IP 时发送。
- 只有蜂窝时，任务保持 `pending`，恢复 Wi-Fi 后补发；页面显示“等待 Wi-Fi”。
- 如果要蜂窝 Webhook，扩展 `cellular_https.c` 支持任意 header 和查询串，约 +1～2 人日，并用真实 SIM 验证 TLS、堆和 AT 调度。
- 蜂窝场景优先推荐云端 Worker 通知，避免在板端再加一条 TLS 路径。

## 11. 资源与容量

| 项目 | 估算 | 说明 |
| --- | ---: | --- |
| 固件增量 | +15～25 KiB | 规则、任务、HTTP 封装；TLS 组件复用 |
| 网页增量 | +5～10 KiB | `webui/src/app.js` 会被编入固件；完整页面也可从 CDN 加载，但内置副本仍会增长 |
| NVS 规则 | ≤3.8 KiB | 最多 6 条，单值不超过 4000 字节 |
| 投递任务区 | 24 KiB | 最多 32 个待投递任务；终态记录保留 7 天 |
| 运行时任务栈 | 4～5 KiB | 独立 `gw_forward` 任务 |
| 事件队列 | 8 项 | 满时置 `rescan`，不丢事件语义 |
| TLS 峰值 | 单连接 | 必须和云同步串行 |

应用槽当前为 1,703,936 字节。实现后应运行：

```powershell
cd firmware
idf.py size
idf.py size-components
idf.py merge-bin
```

并把实际应用镜像字节数、剩余槽空间、最低堆和最大连续块记录到 `docs/verification.md`。

当前 `webui/src/app.js` 约 63 KiB，会被 `gateway_web.c` 直接嵌入固件。新增页面时应尽量复用现有组件和样式，避免再引入图标库、图表库或大型模板字符串。

## 12. 安全与隐私

- 只有管理员会话可以创建、修改、查看转发规则和投递记录；机器 Key 不能访问。
- 默认只允许 `https://`；`http://` 需要显式勾选“允许 HTTP（仅可信局域网）”，页面显示明文传输警告。
- 签名密钥只写不读；`GET` 返回 `secret_set`，不返回原文。
- Webhook URL 的查询串可能包含令牌，审计日志只记录“/forward/rules”或“/forward/deliveries”，不记录完整 URL。
- 请求体不写入日志；错误只保存 HTTP 状态和错误分类。
- 短信正文可能包含验证码、银行通知等敏感内容，页面要提示“只配置可信目标”。
- HMAC 签名覆盖 `timestamp + "." + body`，接收端应校验时间窗口并做恒定时间比较。
- 转发频率限制、规则数量限制、待投递队列上限共同防止短信轰炸和 Webhook 被刷。
- 短信动作要提示计费；不要默认开启“转发全部来信”。
- 删除来信时取消未开始任务；已发出的 Webhook 请求无法撤回，页面应明确说明。

## 13. 分阶段实施

| 阶段 | 范围 | 估算 | 交付物 |
| --- | --- | ---: | --- |
| P0 单 Webhook | 一个固定 URL，全部来信，POST JSON，3 次重试，设置页开关、测试、最近状态 | 1.5～2.5 人日 | 可用的最小转发 |
| P1 规则版 | 6 条规则、发件人/正文匹配、启停、签名、投递记录、删除取消、手动重试 | 3～5 人日 | 推荐的产品形态 |
| P2 短信动作 | `sms` 动作、模板、分段预览、环路保护、发件箱联动 | +2～3 人日 | 传统短信转短信 |
| P3 蜂窝/云端 | 蜂窝自定义 Webhook，或 Worker 通知适配器（Telegram/Bark/邮件） | +1～3 人日 | 远程推送和蜂窝场景 |

建议顺序：

1. 如果目标只是“手机收到通知”，先做云端 C0/C1，不碰固件。
2. 如果目标是设备独立，先做 P0，再升级到 P1。
3. 短信动作 P2 在 P1 稳定后加，不要和 Webhook 同时首发。
4. P3 根据现场网络和推送渠道决定，不默认启用蜂窝 Webhook。

## 14. 验收用例

| 编号 | 操作 | 通过条件 |
| --- | --- | --- |
| F01 | 手机发一条中文短信，规则为“正文包含 验证码” | Webhook 收到完整 JSON，页面显示成功 |
| F02 | Webhook 返回 500 | 任务进入重试，按退避再次发送；页面显示尝试次数 |
| F03 | Webhook 返回 400 | 任务直接失败，不无限重试 |
| F04 | 断开 Wi-Fi 后收信，再恢复 Wi-Fi | 任务保持待投递，恢复后补发；不丢任务 |
| F05 | 投递中重启设备 | 任务恢复为待重试；接收端按 `Idempotency-Key` 去重 |
| F06 | 3 段长短信乱序到达 | 收齐后只生成一个投递任务；重复片不重复投递 |
| F07 | 长短信第 3 片迟到，正文版本变化 | 旧任务取消，新版本生成新任务；不发送旧正文 |
| F08 | 删除来信 | 未开始任务取消；已发出请求无法撤回 |
| F09 | 停用规则 | 新来信不生成任务；已有待投递任务取消 |
| F10 | 配置签名密钥 | 接收端 HMAC 校验通过；错误签名被拒 |
| F11 | 短信动作转发到测试手机 | 发件箱出现任务，手机实收；页面链接到发件箱 |
| F12 | 发件人等于目标号码 | 跳过并记录 `SENDER_IS_TARGET`，不产生短信费 |
| F13 | 20 封突发来信 | 队列不溢出，UART 收信不中断，堆水位可接受 |
| F14 | 规则数量、URL、号码非法 | API 返回 422，旧规则保持不变 |
| F15 | 无管理员会话或机器 Key 访问转发 API | 返回 401/403，不泄露规则和投递记录 |

## 15. 未决问题

实施前需要确认：

1. 第一版出口选 Webhook、云端通知还是短信转短信。
2. 是否允许 `http://` 局域网 Webhook；默认建议关闭。
3. 规则是否只对创建后的来信生效；默认建议是。
4. 删除来信是否取消待投递任务；默认建议是。
5. 短信动作是否允许正文以 `[转发]` 开头；默认建议禁止，防环路。
6. 蜂窝 Webhook 是否纳入第一版；默认建议不纳入，走云端通知。
7. 投递记录保留多久；默认建议终态保留 7 天，失败记录保留 30 天。
8. 是否需要“每日摘要”而不是逐条推送；这更适合放在云端 Worker。

## 附录 A：示例规则

```json
{
  "version": 1,
  "rules": [
    {
      "id": "fwd_11111111111111111111111111111111",
      "name": "验证码",
      "enabled": true,
      "sender_contains": "",
      "text_contains": "验证码",
      "action": "webhook",
      "url": "https://push.example.com/sms",
      "secret": "replace-with-random-secret",
      "allow_http": false,
      "created": 1764650000
    },
    {
      "id": "fwd_22222222222222222222222222222222",
      "name": "家人来信转短信",
      "enabled": false,
      "sender_contains": "+8613800138000",
      "text_contains": "",
      "action": "sms",
      "to": "+8613900139000",
      "template": "[转发] {sender}: {text}",
      "created": 1764650000
    }
  ]
}
```

## 附录 B：示例投递任务

```json
{
  "id": "dlv_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "rule": "fwd_11111111111111111111111111111111",
  "message": "0123456789abcdef0123456789abcdef",
  "version": 1,
  "state": "retry",
  "attempts": 2,
  "next_at": 1764650400,
  "last_http": 503,
  "last_error": "HTTP_5XX",
  "outbox_id": "",
  "created": 1764650000,
  "ended": 0
}
```

## 附录 C：参考资料

- [项目一期开发计划](../WiFi-4G短信网关一期开发计划.md)
- [部署指南](./deployment.md)
- [验证记录](./verification.md)
- [REST 接口](./api/phase1.openapi.yaml)
- [Cloudflare D1 批处理](https://developers.cloudflare.com/d1/worker-api/d1-database/#batch)
- [ESP-IDF HTTP 客户端](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/api-reference/protocols/esp_http_client.html)
- [ESP-IDF NVS](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/api-reference/storage/nvs_flash.html)
