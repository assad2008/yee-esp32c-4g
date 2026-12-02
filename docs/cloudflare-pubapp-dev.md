# 4gwifi 部署到 Cloudflare · pubapp.dev

适用环境为单台 ESP32-C3 / ML307A、PowerShell 7.1 及以上、Node.js 24。示例项目目录为 `C:\Users\assad\Desktop\4gwifi`，设备 ID 暂定 `gateway-01`。本文提供上线步骤；域名占用、账户权限及公网结果须在你的账户中确认。

**第一次部署，先完成第 1～5 节。** 即使开发板还没有可烧录固件，也可以用一条模拟来信验证“上报 → D1 → 管理员网页登录”。第 6 节接入真机。第 7 节仅在需要从外网操作开发板时执行。

## 1. 域名和资源清单

| 计划使用的域名 | 承载服务 | 谁来访问 | 认证方式 |
| --- | --- | --- | --- |
| `sms-assets.pubapp.dev` | Pages，提供版本化 JS/CSS | 浏览器 | 公开静态资源，浏览器核对 SHA-384 |
| `sms-ingest.pubapp.dev` | Worker，接收上报并写 D1 | ESP32 主动联网 | 项目自己的 `DEVICE_TOKEN` |
| **`sms-history.pubapp.dev`** | 同一个 Worker，提供云端历史页面 | 管理员浏览器 | Access 邮箱登录 + Worker 校验 JWT 及邮箱 |
| `sms-admin.pubapp.dev` | 可选，Tunnel 转发至板上 HTTPS | 远程管理员 | Access 管理员策略 + 板上管理员登录 |
| `sms-api.pubapp.dev` | 可选，同一 Tunnel 转发发件及状态查询 | 外部业务系统 | Access Service Token + 板上业务 API Key |

日常查已归档短信，打开 **https://sms-history.pubapp.dev/**。实时读板、回复、发件和改配置，使用局域网板卡地址或远程管理域。板卡、现场电脑都关机后，已同步历史仍由 Worker 和 D1 提供。Pages 的验收地址是 `/manifest.json`，其根目录没有管理首页。

在 Cloudflare 控制台打开 **pubapp.dev → Overview**，确认区域为 **Active**，然后在 **DNS → Records** 检查上表的子域名是否已有业务。域名如已占用，先选另一个名称，再同步修改文中的绑定和配置。使用各服务的自定义域名流程即可创建对应记录。[Workers 自定义域名](https://developers.cloudflare.com/workers/configuration/routing/custom-domains/) · [Pages 自定义域名](https://developers.cloudflare.com/pages/configuration/custom-domains/)

## 2. 登录并发布静态资源

在项目根目录打开 PowerShell。Wrangler 登录时，在浏览器授权拥有 `pubapp.dev` 的账户。若 `whoami` 显示多个账户，可在此 PowerShell 中设置 `$env:CLOUDFLARE_ACCOUNT_ID` 为目标账户的 Account ID。

```powershell
$project = 'C:\Users\assad\Desktop\4gwifi'
Set-Location $project
npx wrangler@4 login
npx wrangler@4 whoami
node webui/build.mjs --pin
node --test tests/host/*.test.mjs
```

测试通过后创建 Pages 项目。下面使用 Direct Upload，生产分支名为 `main`。已有同名项目时，确认确属本项目后直接部署。可在 `pages project list` 中核对。

```powershell
npx wrangler@4 pages project create pubapp-sms-assets --production-branch main
npx wrangler@4 pages deploy ./webui/dist --project-name pubapp-sms-assets --branch main
```

到 **Workers & Pages → pubapp-sms-assets → Custom domains → Set up a custom domain**，添加 `sms-assets.pubapp.dev`，确认 DNS 并等待状态为 Active。上传目录仅选 `webui/dist`。构建产物中的 `_headers` 让浏览器可以跨域匿名加载资源。[Pages Direct Upload](https://developers.cloudflare.com/pages/get-started/direct-upload/) · [自定义域绑定](https://developers.cloudflare.com/pages/configuration/custom-domains/)

```powershell
$assetBase = 'https://sms-assets.pubapp.dev/'
$manifest = Invoke-RestMethod ($assetBase + 'manifest.json')
foreach ($asset in @($manifest.js, $manifest.css)) {
    curl.exe -sSI ($assetBase + $asset.path)
}
```

**通过条件**：两个文件均返回 200，类型分别为 JavaScript 和 CSS，响应带 `Access-Control-Allow-Origin: *`。更新时把旧固件仍引用的文件一并放入新的部署目录。`--pin` 同时更新固件和 Worker 的摘要清单；发布顺序为静态文件先上线，再更新引用新清单的 Worker 和固件。

## 3. 为云端历史配置管理员登录

1. 首次进入 **Cloudflare Zero Trust** 时设置团队名称。记下实际的团队地址，例如 `https://your-team.cloudflareaccess.com`。Worker 接受该格式的小写团队域名，末尾不加斜杠。
2. 在身份提供商设置中启用 **One-time PIN**，也可使用能返回管理员邮箱的现有身份提供商。邮箱验证码适合先完成单人部署。
3. 在 **Access → Applications** 添加 **Self-hosted** 应用，名称可填 `4gwifi-history`。Public hostname 填 `sms-history.pubapp.dev`，路径留空，保护整个主机及其 API。
4. 添加 **Allow** 策略，Include 选择 **Emails** 并填允许访问的完整邮箱。为应用启用刚才选定的登录方式。
5. 打开这个历史应用的详情，复制 **Application Audience（AUD）Tag**。稍后将它填入 `ACCESS_AUD`，并把同一组管理员邮箱填入 `ADMIN_EMAILS`。多人使用英文逗号分隔。

设备上报域使用固件支持的 Bearer 认证。公开资源域和上报域应能直接返回静态文件或 Worker JSON。如果账户中已有覆盖 `*.pubapp.dev` 的 Access 策略、交互式挑战或缓存规则，需核对其匹配范围。历史和实时业务 API 应遵守源站的 `Cache-Control: no-store`。[Access 应用令牌](https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/authorization-cookie/application-token/) · [邮箱验证码](https://developers.cloudflare.com/cloudflare-one/integrations/identity-providers/one-time-pin/)

## 4. 建 D1 并部署 Worker

首先在项目根目录创建数据库，复制输出中的 `database_id`。如已创建，请用 `npx wrangler@4 d1 list` 找回现有 ID。

```powershell
Set-Location $project
npx wrangler@4 d1 create wifi4g-inbox
Set-Location (Join-Path $project 'cloud')
```

在 `cloud/wrangler.jsonc` 中保存下面的完整配置，替换标有 `REPLACE_` 的四项。D1 绑定名固定为 `DB`，Worker 入口和迁移路径均相对 `cloud` 目录解析。可先对照仓库里的 `cloud/wrangler.example.jsonc`。

```json
{
  "name": "wifi4g-inbox",
  "main": "worker/index.mjs",
  "compatibility_date": "2026-01-15",
  "workers_dev": false,
  "preview_urls": false,
  "routes": [
    {"pattern": "sms-ingest.pubapp.dev", "custom_domain": true},
    {"pattern": "sms-history.pubapp.dev", "custom_domain": true}
  ],
  "vars": {
    "DEVICE_ID": "gateway-01",
    "INGEST_HOST": "sms-ingest.pubapp.dev",
    "HISTORY_HOST": "sms-history.pubapp.dev",
    "ACCESS_ISSUER": "https://REPLACE_TEAM.cloudflareaccess.com",
    "ACCESS_AUD": "REPLACE_HISTORY_APP_AUD",
    "ADMIN_EMAILS": "REPLACE_ADMIN_EMAIL",
    "ASSET_BASE_URL": "https://sms-assets.pubapp.dev/"
  },
  "d1_databases": [{
    "binding": "DB",
    "database_name": "wifi4g-inbox",
    "database_id": "REPLACE_D1_UUID",
    "migrations_dir": "migrations"
  }]
}
```

在密码管理器中生成独立的 64 位随机十六进制字符串，保存为本设备的**上报令牌**。在 `cloud` 目录依次执行下列命令；最后一条命令在交互提示中粘贴该值。首次部署和设置 Secret 之间，上报端点会返回 `503 INGEST_NOT_CONFIGURED`。

```powershell
npx wrangler@4 d1 migrations apply wifi4g-inbox --remote
npx wrangler@4 d1 execute wifi4g-inbox --remote --command "SELECT COUNT(*) AS inbox_rows FROM inbox_messages"
npx wrangler@4 deploy
npx wrangler@4 secret put DEVICE_TOKEN
```

**通过条件**：迁移成功，查询返回行数，新库应为 0；Worker 控制台列出两个自定义域和 D1 绑定 `DB`，以及名为 `DEVICE_TOKEN` 的 Secret。两个域名分别控制请求进入上报路由和历史路由。[Cloudflare D1](https://developers.cloudflare.com/d1/get-started/) · [Worker Secrets](https://developers.cloudflare.com/workers/configuration/secrets/)

## 5. 无开发板也能完成的云端验收

先验证身份边界，再写一条可辨认的测试记录。

```powershell
curl.exe -i -X POST https://sms-ingest.pubapp.dev/device/v1/inbox -H "Content-Type: application/json" -d "{}"
```

预期为 HTTP 401，JSON 错误码 `AUTH_REQUIRED`。用无痕窗口打开 `https://sms-history.pubapp.dev/`，应先看到 Access 登录。允许的邮箱登录后，新库应显示空收件箱。

然后在 PowerShell 7.1 及以上版本执行下一段。输入第 4 节保存的上报令牌。它会向 D1 写入**一条模拟来信**，不会经过蜂窝网络发短信。

```powershell
$env:GW_DEVICE_TOKEN = Read-Host '设备上报令牌' -MaskInput
$ingestHeaders = @{ Authorization = "Bearer $env:GW_DEVICE_TOKEN" }
$testBody = @{
    device_id       = 'gateway-01'
    message_id      = [guid]::NewGuid().ToString('N')
    content_version = 1
    sender          = 'CF-TEST'
    body            = 'pubapp.dev 部署验收'
    received_at     = $null
    time_source     = 'unknown'
    assembly_state  = 'complete'
    parts_total     = 1
    parts_received  = 1
} | ConvertTo-Json -Compress
$upload = @{
    Method      = 'Post'
    Uri         = 'https://sms-ingest.pubapp.dev/device/v1/inbox'
    Headers     = $ingestHeaders
    ContentType = 'application/json; charset=utf-8'
    Body        = [Text.Encoding]::UTF8.GetBytes($testBody)
}
Invoke-RestMethod @upload
Invoke-RestMethod @upload
```

两次响应应为 `status=stored`，具有相同的 `message_id` 和 `content_hash`。刷新历史页，只应新增一条 `CF-TEST`。需要清理时，可在历史页删除这条测试记录。D1 会保留删除标记，防止上报重放让正文重新出现。

## 6. 板端接入云同步

本项目固件完成构建、烧录、配网并登录后，在连接设备的 Windows 电脑上执行。COM8 换成实际串口，先关闭串口监视器。设备需取得时间以校验云端 HTTPS 证书。项目已有的固件构建及实物验证状态见 `docs/verification.md`，首次板端设置见 `docs/provisioning.md`。

```powershell
Set-Location $project
python -m pip install -r tools/requirements.txt
$env:GW_DEVICE_ID = 'gateway-01'
$env:GW_INGEST_URL = 'https://sms-ingest.pubapp.dev'
$env:GW_HISTORY_URL = 'https://sms-history.pubapp.dev/'
$env:GW_DEVICE_TOKEN = Read-Host '与 Worker DEVICE_TOKEN 相同的值' -MaskInput
python tools/provision.py --port COM8 cloud
Remove-Item Env:GW_DEVICE_TOKEN
```

工具输出 `OK` 表示配置已写入。`GW_INGEST_URL` 只填写协议和主机名；多写末尾的 `/` 或 `/device/v1/inbox` 会被固件拒绝。设备系统设置中的前端资源基址填 `https://sms-assets.pubapp.dev/`，点击“校验并保存”。`Cloudflare 同步` 中也可直接填写上报基址、设备 ID、令牌和历史页地址，令牌留空表示保持原值。可从设备局域网 HTTPS 地址的 `/basic?box=settings` 或完整管理界面的「系统设置」进入。

给设备 SIM 发送带唯一编号的一条测试短信。先看本机收件箱，再看 `sms-history.pubapp.dev`，核对正文和归档状态。板卡关机后，刷新历史页应仍能查看该条消息。

## 7. 可选：外网实时管理与业务发件

准备一台与开发板在同一局域网的常开主机，以下示例为 Windows。为板卡保留 DHCP 地址，记录设备证书上的实际主机名（如 `4gwifi-xxxx.local`，用于 Tunnel 的 `originServerName`）。mDNS 已关闭，先用板卡 IP 确认能够打开 HTTPS 管理页。

**先配置 Access。** 为 `sms-admin.pubapp.dev` 创建独立 Self-hosted 应用，使用第 3 节的管理员邮箱 Allow 策略。为 `sms-api.pubapp.dev` 创建另一应用，在 Service Credentials 中生成业务系统专用 Service Token，然后添加 **Service Auth** 策略，仅 Include 该 Service Token。两个应用均覆盖整个对应主机。[Service Token 使用说明](https://developers.cloudflare.com/cloudflare-one/access-controls/service-credentials/service-tokens/)

**建立本地管理的 Tunnel。** 在现场主机安装 `cloudflared`，使用项目的 `deploy/tunnel/config.example.yml` 作为起点。下面以 Windows 用户 `assad`、板卡 IP `192.168.1.60` 为例。首次执行 `login` 时在浏览器选择 `pubapp.dev`，创建命令会给出隧道 UUID 和凭据文件路径。

```powershell
winget install --id Cloudflare.cloudflared --exact
cloudflared tunnel login
cloudflared tunnel create pubapp-4gwifi
```

将配网时生成的本设备 CA 公钥证书复制到现场主机，并转换为 PEM。下例假设当前目录已有 `gateway-01-ca.cer`。Tunnel 使用它验证板卡的 HTTPS 证书。

```powershell
$tunnelDir = Join-Path $env:USERPROFILE '.cloudflared'
$tunnelCfg = Join-Path $tunnelDir 'pubapp-4gwifi.yml'
certutil -encode .\gateway-01-ca.cer (Join-Path $tunnelDir 'sms-origin-ca.pem')
```

将下面内容保存到 `$tunnelCfg`。替换 UUID、用户目录、板卡 IP 及证书主机名。最后一条匹配所有剩余请求，并返回 404。

```yaml
tunnel: REPLACE_TUNNEL_UUID
credentials-file: C:/Users/assad/.cloudflared/REPLACE_TUNNEL_UUID.json
originRequest:
  originServerName: 4gwifi-xxxx.local
  caPool: C:/Users/assad/.cloudflared/sms-origin-ca.pem
ingress:
  - hostname: sms-admin.pubapp.dev
    service: https://192.168.1.60:443
  - hostname: sms-api.pubapp.dev
    path: '^/api/v1/outbox(/out_[0-9a-f]{32})?$'
    service: https://192.168.1.60:443
  - service: http_status:404
```

```powershell
cloudflared tunnel --config $tunnelCfg ingress validate
cloudflared tunnel --config $tunnelCfg ingress rule https://sms-api.pubapp.dev/api/v1/inbox
cloudflared tunnel route dns pubapp-4gwifi sms-admin.pubapp.dev
cloudflared tunnel route dns pubapp-4gwifi sms-api.pubapp.dev
cloudflared tunnel --config $tunnelCfg run pubapp-4gwifi
```

第二条命令应匹配末尾的 404 规则。先以前台进程联调，验收后再按现场操作系统配置开机服务，并确保服务账号可读配置、隧道 JSON 和 CA 文件。前台进程退出或主机休眠会中断远程实时功能。[本地管理 Tunnel 的官方步骤](https://developers.cloudflare.com/cloudflare-one/networks/connectors/cloudflare-tunnel/do-more-with-tunnels/local-management/create-local-tunnel/)

**业务 API 验收。** 在板上“系统设置”给业务系统签发独立 API Key。下面用同一调用方已有的任务 ID 做只读查询。先在本机安全设置所列环境变量。

```powershell
$apiHeaders = @{
    'CF-Access-Client-Id'     = $env:CF_ACCESS_CLIENT_ID
    'CF-Access-Client-Secret' = $env:CF_ACCESS_CLIENT_SECRET
    Authorization             = "Bearer $env:SMS_DEVICE_TOKEN"
}
Invoke-RestMethod -Uri "https://sms-api.pubapp.dev/api/v1/outbox/$env:SMS_JOB_ID" -Headers $apiHeaders
```

首次没有任务时，可先用格式正确的未知 ID（`out_` 加 32 个小写十六进制字符）测试链路，双重认证成功后预期收到**板端 JSON 404**。验证真实发件时，使用同一组请求头，对 `POST /api/v1/outbox` 再加 `Idempotency-Key`，正文为 `{"to":"测试手机号码","text":"网关联调编号"}`。将号码替换成自己的测试手机；该调用会实际发短信，可能按段计费。同一业务事件重试沿用同一个键。新任务预期 202，重复提交同一内容预期 200 和原任务 ID。

## 8. 常见现象与定位

| 现象 | 优先检查 |
| --- | --- |
| 资源域可访问，但完整界面加载失败 | 请求 `manifest.json` 中实际的 JS/CSS 路径，核对 200、MIME、CORS、SRI，以及已烧录固件对应的旧资源是否仍存在。 |
| 设备上报拿到 HTML 或登录跳转 | 上报域被 Access 通配策略或交互式挑战拦住。设备应收到 Worker 的 JSON 回执。 |
| 上报返回 `AUTH_REQUIRED` / `DEVICE_MISMATCH` | 依次比对 `GW_DEVICE_TOKEN` 和 Worker Secret、`GW_DEVICE_ID` 和 `DEVICE_ID`。业务发件 Key 用于另一个入口。 |
| 能收到邮箱验证码，登录后显示 `INVALID_IDENTITY` / `DEVICE_FORBIDDEN` | 核对团队 issuer、历史应用自己的 AUD、登录邮箱及 `ADMIN_EMAILS`。 |
| 返回 `STORAGE_UNAVAILABLE` | 检查 Worker 日志、D1 绑定 `DB`、生产数据库 UUID，以及针对 `--remote` 的迁移结果。 |
| 远程管理报 502，但云端历史正常 | 在连接器上访问板卡 HTTPS，检查板卡 IP、证书 SAN、`originServerName`、CA 路径与服务账号读权限。 |
| 业务请求返回登录页、403 或 401 | 先检查 Access 的 Service Auth 和两个 CF 请求头，再检查板端 Bearer Key 是否已撤销。真实任务查询还需匹配签发 Key 的逻辑调用方。 |

## 9. 需要你提供的信息

**现在只需确认两项**：`pubapp.dev` 在 Cloudflare 的状态是否为 Active，以及允许登录短信历史的管理员邮箱。本文默认设备 ID 为 `gateway-01`、子域名使用第 1 节规划；如已有命名或域名冲突，再告诉我需要调整哪一项。

建库和创建 Access 应用后，如果希望由我补齐部署配置，可以提供 **D1 Database ID、Zero Trust 团队名称、历史应用 AUD**。需要外网实时发件时，再提供 **现场常开主机系统、板卡局域网 IP、证书主机名**。账户密码、邮箱验证码、Worker 上报令牌、Access Client Secret、设备 API Key 和隧道凭据 JSON 均由你在本地或控制台录入。
