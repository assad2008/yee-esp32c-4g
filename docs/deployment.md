# 静态前端、云端历史与远程管理

使用 pubapp.dev 上线时，请按[专用部署手册](./cloudflare-pubapp-dev.md)配置域名、权限和设备上报，再逐项验收。

## 升级至支持短信中心时间的版本

先发布当前 Web 静态资源，在 `cloud` 目录执行 `npx wrangler@4 d1 migrations apply wifi4g-inbox --remote` 应用 `0002_carrier_time.sql`，再部署 Worker，最后更新设备固件。迁移只增加可空字段。旧固件的上传和旧回执继续使用原摘要，已有历史的短信中心时间保持空值。新固件收到有效短信中心时间时，会把它纳入回执摘要。


## 发布前端

在根目录运行 `node webui/build.mjs --pin`。将 `webui/dist/` 的内容原样发布到 Cloudflare Pages 或 HTTPS 静态主机。分发目录包括 `releases/`、`manifest.json` 和 `_headers`。固件和 Worker 各自使用同次生成的清单。保留已有设备正在使用的旧版本文件，避免 CDN 二次压缩改写 JS/CSS 的解压后字节。

登录设备后打开「系统设置 → 前端资源地址」。在“HTTPS CDN 基址”填入以斜杠结尾的地址，点击“校验并保存”。浏览器匿名下载两个文件并核对 SHA-384，成功后重新打开设备首页。局域网 HTTP 首页直接加载固件内置的管理界面。HTTPS 首页也可从固件加载，配置 CDN 后则使用已校验的 CDN 资源。串口配网后仍通过完整管理界面管理；`/setup` 仅用于设备热点配网。云端历史的资源基址在 Worker 中独立配置。

## Worker 和 D1

在 Cloudflare 为历史域创建 Access 自托管应用，Allow 策略只允许本设备管理员。记录该应用的 AUD 和团队 HTTPS 域名。上报域、历史域和静态资源域分别使用自己的地址。

```powershell
cd cloud
Copy-Item wrangler.example.jsonc wrangler.jsonc
npx wrangler d1 create wifi4g-inbox
```

将返回的数据库 ID 填入 `wrangler.jsonc`。同步替换两个自定义域名及 `INGEST_HOST`、`HISTORY_HOST`、`DEVICE_ID`、`ACCESS_ISSUER`、`ACCESS_AUD`、`ADMIN_EMAILS`、`ASSET_BASE_URL`。单设备部署的管理员邮箱白名单绑定此实例的设备 ID。将独立随机设备上报令牌设为 Worker Secret。

```powershell
npx wrangler secret put DEVICE_TOKEN
npx wrangler d1 migrations apply wifi4g-inbox --remote
npx wrangler deploy
```

在可信 USB 维护终端，将同一个上报令牌放入 `GW_DEVICE_TOKEN` 环境变量。其余三项如下，使用自己的域名。上报基址只包含 HTTPS 协议和主机，末尾无斜杠。

```powershell
$env:GW_DEVICE_ID = 'gateway-01'
$env:GW_INGEST_URL = 'https://sms-ingest.example.com'
$env:GW_HISTORY_URL = 'https://sms-history.example.com/'
python tools/provision.py --port COM8 cloud
```

设备联网后，也可在「系统设置 → Cloudflare 同步」填写上报基址、设备 ID、上报令牌和历史页地址。令牌留空表示保持已保存的值，页面不会回显令牌。「Cloudflare 穿透」可保存实时管理与业务 API 的公网地址；Tunnel 连接器仍需在现场主机运行，设备端只保存入口地址。

设备取得可信时间后，经 HTTPS 发送已持久化的来信。本机确认消息 ID、版本和摘要后才更新同步状态。Worker 单独验证 Access 签名、受众、签发方、时效与管理员邮箱。在设备关闭的情况下，历史域仍可访问已同步记录。历史页的读状态和删除通过同源接口提交，删除标记防止旧正文重放。

## 实时管理和业务 API

穿透或反向代理可以将整个站点转发到 `http://设备IP:80`，连接器能路由到板卡即可。完整界面通过同源 Cookie 和 JSON API 工作，请保留请求路径、方法、请求头、Cookie 与 Origin。代理需要改写 `Host` 时，同时转发浏览器的 `Sec-Fetch-Site`，或由代理设置 `X-Forwarded-Host` 为外部主机名及端口。

将公网入口配置为 HTTPS，并在开启公网访问前通过局域网修改设备的初始管理员密码。代理到板卡的 HTTP 链路应在受信任的网络内。

如需加密代理到板卡的链路，可采用以下 Cloudflare Tunnel HTTPS 回源示例。

现场运行 cloudflared 的电脑、路由器或 NAS 需要能访问板卡。复制并修改 `deploy/tunnel/config.example.yml`。将设备 CA 从 DER 转为 PEM（例如 `certutil -encode gateway-01-ca.cer sms-origin-ca.pem`），将 `originServerName` 改为设备证书里的实际主机名，`service` 改为局域网保留 IP。

为实时管理域单独设置 Access 管理员策略；为业务 API 域建立 Service Auth 策略。业务系统同时提供 `CF-Access-Client-Id`、`CF-Access-Client-Secret` 和设备自己的 `Authorization: Bearer …`。隧道模板的 API 域只匹配发件集合及指定格式的单条任务路径，设备仍检查方法、身份与任务归属。使用 cloudflared 的 `tunnel ingress validate` 检查现场配置，再在手机蜂窝网络测试。

## 上板验收

使用带唯一编号的测试短信串起收件、网页回复、API 提交、分片回执、手机实收和 D1 历史。最后分别关闭连接器和开发板，验证局域网、云历史和实时入口各自的行为。填盘、断电窗口、弱信号和 24 小时压测按开发计划 T01～T20 记录。

「系统设置 → 云同步策略」的蜂窝开关默认关闭。设备使用模组已配置或由运营商下发的 APN。Wi-Fi 有 IP 时优先走 Wi-Fi。蜂窝同步开启后，待上传来信和已读、删除操作会在 Wi-Fi 无 IP 时走 4G。纯后台云端状态轮询在 4G 下每 5 分钟最多发起一次。

1. 保持蜂窝开关关闭，断开 Wi-Fi 后向设备发送测试短信。确认短信保存在本机，恢复 Wi-Fi 后 D1 收到回执。
2. 确认 SIM 流量可用并开启蜂窝同步，再断开 Wi-Fi，重启设备并发送带新编号的短信。核对 D1 入库及设备回执。上传期间另发一条短信，并核对两条短信均已落盘和同步。
3. 恢复 Wi-Fi，查看「设备信息 → 云同步诊断」中的同步网络是否恢复为 Wi-Fi。
