# YeeESP32C4G 短信网关

基于 ESP32-C3 和 ML307A 的短信网关。ESP32-C3 通过 Wi-Fi 提供网页管理和 REST API，ML307A 通过 UART1 以 PDU 模式收发短信。设备将来信和发件队列保存在本地，支持长短信重组、按业务键幂等发件、SIM 指纹绑定和断电恢复。

配置 Cloudflare Worker 和 D1 后，设备在网络恢复时补传待同步的来信。上报地址、设备 ID、令牌、历史页地址及穿透入口可在「系统设置」中维护，也可继续使用 USB 配网工具写入。管理员可在「系统设置 → 云同步策略」开启蜂窝同步，让设备在 Wi-Fi 未取得 IP 时使用 SIM 卡流量。

管理员还可以创建一次性、每日或每周重复的定时短信，到点后自动加入发件队列，并保留执行记录；联系人和短信模板可在本机维护，配置支持包含业务 API Key 的备份与恢复。发件箱会按模组上报的送达回执更新分片状态，能否拿到回执取决于模组和运营商。设备信息页提供 DNS/TCP/TLS 网络探测、近期信号历史和 CPU 温度，收件箱、发件箱与操作日志支持分页查看。

## 硬件

当前板卡配置为 `v5.1_261004`，ESP32-C3 + ML307A，Flash 容量 4 MiB，应用槽 `0x1A0000`，短信数据分区 `0x350000`（`0xA0000`）。模组接 UART1，TX 为 GPIO3、RX 为 GPIO4，使能脚 GPIO5，115200 8N1；引脚定义见 [`board_profile.c`](firmware/components/board/board_profile.c)。

![开发板正面](A.png)

板面标识、排孔接线、首上电顺序和排查表见[开发方案](WiFi-4G开发板开发方案.md)，背面接口布局见[背面照片](B.png)。

## 开始使用

| 我想做什么 | 入口 |
| --- | --- |
| 烧录固件、通过 USB 或手机配网、恢复管理员密码 | [设备配网与现场恢复](docs/provisioning.md) |
| 部署 CDN 资源、云端历史、远程管理或远程发件 | [部署指南](docs/deployment.md) |
| 从业务系统发短信或查询发送结果 | [REST 接口](docs/api/phase1.openapi.yaml)和下方调用示例 |
| 一条命令提交代码、构建固件并烧录设备 | [固件发布技能](.opencode/skills/yee-firmware-release/SKILL.md) |
| 查看需求、引脚和硬件验收条件 | [一期开发计划](WiFi-4G短信网关一期开发计划.md) |
| 浏览全部文档 | [文档索引](#文档索引) |

### 烧录固件

首次写板前，按[配网指南](docs/provisioning.md#1-首次安装固件)备份原厂 4 MiB Flash。下面的串口示例使用 `COM8`，请在 Windows 设备管理器中核对实际端口。烧录或运行 USB 工具前，先关闭串口监视器。

- **升级已配置的设备**。从 [GitHub Actions](https://github.com/assad2008/yee-esp32c-4g/actions/workflows/firmware.yml) 下载 `4gwifi-esp32c3-upgrade`，解压后在包内执行下面的命令。

  ```powershell
  python -m pip install "esptool>=5.7,<6"
  python .\upgrade.py --port COM8
  ```

  工具先核对包内 `wifi4g_gateway.bin`、`partition-table.bin` 的 SHA-256，再读取板端分区表和 OTA 启动记录，只写应用区，保留配网、管理员密码、Key、SIM 绑定和短信数据。分区表不一致，或当前启动槽不是 `ota_0`（例如已从 `ota_1` 启动）、otadata 无效时，工具会拒绝烧录。

- **首次安装 CI 固件**。从 Actions 下载 `4gwifi-esp32c3-first-install`，在镜像目录用 `Get-FileHash -Algorithm SHA256 .\merged-binary.bin` 核对同包的 `SHA256SUMS`。以下命令会覆盖镜像范围内的配置区，仅用于首次安装。

  ```powershell
  python -m esptool --chip esp32c3 --port COM8 write-flash 0x0 .\merged-binary.bin
  ```

- **使用本机构建的固件**。首次安装从 `firmware` 目录执行 `idf.py -p COM8 flash`。已有设备要升级时，按[配网指南](docs/provisioning.md#11-升级已配置的设备)用同一次构建的应用和分区表打包，再运行 `python tools/upgrade.py --package <目录> --port COM8`。加 `--check` 可只校验升级包，不打开串口。

### 配网与登录

准备一条支持数据传输的 USB 线和 2.4 GHz Wi-Fi。在项目根目录安装 USB 工具依赖后，可以选择直接通过 USB 配网，或让手机连接设备热点进行配网。烧录后可先配网和登录，短信联调时再插入已开通短信的 SIM 卡。当前固件已关闭 WPA3 和 IPv6，请使用 WPA2 或开放网络，并通过 IPv4 地址访问。

```powershell
python -m pip install -r tools/requirements.txt
python tools/provision.py --port COM8 wifi
```

- **USB 配网**。按提示输入 Wi-Fi 名称和密码，成功后打开工具显示的局域网管理地址。连接失败时可加 `--verbose`，查看 Wi-Fi 和 DHCP 日志。设备取得 DHCP 地址后才保存候选网络，试连超时会回退原配置。
- **手机热点配网**。首次开机自动开放热点。执行 `python tools/provision.py --port COM8 setup` 可重新开启热点并查看随机口令。手机连接 `4gwifi-xxxx` 后，手动打开 `http://192.168.4.1/setup`。试连成功后，将手机切回目标 Wi-Fi，再访问设备的局域网 IP。
- **网页登录**。在设备所在局域网打开 `http://设备IP/`。账户固定为 `admin`，首次登录密码为 `123654!`，已有自定义密码时继续使用当前密码。登录后可在设置中改为 10～128 字节的新密码，开启公网入口前须先完成修改。需要局域网 HTTPS 或恢复管理员密码时，按[现场恢复指南](docs/provisioning.md)操作。

| 遇到的问题 | 检查方法 |
| --- | --- |
| Wi-Fi 已连接，网页打不开 | 电脑或手机切到设备所在网络，直接访问 USB 工具显示的 IPv4 地址。检查路由器的客户端隔离设置，确认终端能访问该地址。 |
| 完整管理页加载失败 | 先确认设备同源 `/` 可访问并清除浏览器缓存；若配置了 CDN，检查“系统设置 → 前端资源地址”和资源完整性，必要时通过串口重新配网或重新烧录固件。 |
| 本地可用，经反向代理提交表单返回 403 | 核对代理是否保留外部 `Host`。需要改写 `Host` 时，按[部署指南](docs/deployment.md#实时管理和业务-api)转发 `Sec-Fetch-Site` 或设置 `X-Forwarded-Host`。 |
| 串口升级提示启动槽不匹配 | 设备当前从 `ota_1` 启动，而升级包只写 `ota_0`。先核对板端固件和启动记录，不要直接擦除。 |

### 在电脑上预览管理界面

在项目根目录运行 `node tools/preview.mjs`，打开 `http://127.0.0.1:4173/`（可用 `PORT` 环境变量改端口）。预览默认已登录，可查看模拟来信、回复、提交任务、管理定时短信和资料库、签发演示 Key，不会收发真实短信或访问云端；操作日志接口返回空列表。退出后可用 `admin` / `123654!` 重新登录。数据保存在当前进程内存中，停止进程后清空。

### 一键发布

仓库内的发布技能把「提交、推送、等待 Actions、下载校验产物、烧录」串成一条命令，只适用于本仓库，并会先运行主机测试：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .opencode/skills/yee-firmware-release/scripts/release-flash.ps1 `
  -Message "<提交说明>" -Port COM8
```

默认使用 `-Package upgrade`，只有明确要全量重装时才加 `-Package first-install`。参数、失败处理和红线见[技能说明](.opencode/skills/yee-firmware-release/SKILL.md)。

## 构建固件和前端

固件使用 ESP-IDF 5.5.4，目标为 `esp32c3`。首次构建时，ESP-IDF Component Manager 会获取 LittleFS 依赖。固件构建会直接嵌入 `webui/src` 中的 JS 和 CSS。

```powershell
cd firmware
idf.py build
idf.py merge-bin
idf.py size-components
(Get-Item build/wifi4g_gateway.bin).Length
```

单个应用槽大小为 1,703,936 字节（`0x1A0000`）。`build/wifi4g_gateway.bin` 是应用镜像，`build/merged-binary.bin` 是包含启动程序、分区表和应用的合并镜像。设备信息页报告固件 `1.0.0`、界面 `0.1.0`，可在升级后据此确认版本。

发布 CDN 静态资源时，在项目根目录使用 Node.js 24 运行 `node webui/build.mjs --pin`。该命令生成 `webui/dist/`，并同步更新固件和 Worker 引用的资源路径及 SHA-384 摘要。Windows 若将 `webui/src/app.js` 或 `webui/src/app.css` 检出为 CRLF，资源摘要会与仓库记录不同。发布时应使用同一次生成的静态资源和清单来构建固件与部署 Worker；与 GitHub Actions 的 Linux 构建配套发布时，保持源文件为 LF。发布步骤见[部署指南](docs/deployment.md#发布前端)。

## 通过 API 发一条短信

管理员在系统设置中为每个业务系统签发机器 Key。机器 Key 可提交发件并查询本调用方的任务。同一业务事件重试时，沿用相同的 `Idempotency-Key`、号码和正文。调用前请填入设备基址 `SMS_BASE_URL`（末尾无斜杠）、机器 Key `SMS_DEVICE_TOKEN`、业务事件编号 `SMS_EVENT_ID` 和测试手机号 `SMS_TEST_PHONE`。

```powershell
$headers = @{ Authorization = "Bearer $env:SMS_DEVICE_TOKEN"; 'Idempotency-Key' = $env:SMS_EVENT_ID }
$payload = @{ to = $env:SMS_TEST_PHONE; text = '设备联调，请回复收到。' } | ConvertTo-Json -Compress
$job = Invoke-RestMethod -Method Post -Uri "$env:SMS_BASE_URL/api/v1/outbox" -Headers $headers -ContentType 'application/json; charset=utf-8' -Body ([Text.Encoding]::UTF8.GetBytes($payload))
Invoke-RestMethod -Uri "$env:SMS_BASE_URL/api/v1/outbox/$($job.id)" -Headers @{ Authorization = $headers.Authorization }
```

新任务返回 HTTP 202。相同请求重放返回 200 和原 ID，内容冲突返回 409。`status` 的 `submitted` 表示模组已向运营商提交，最终的手机实收要看同一条任务的 `delivery_status`：`unconfirmed`、`partial`、`delivered` 或 `failed`，它来自模组上报的送达回执。遇到 `partial` 或 `unknown` 时先停止自动重发，再核实分片和接收手机。设备默认每分钟最多 5 段、滚动 24 小时最多 50 段，每个机器调用方另限每分钟 3 段和每天 30 段。管理员可在设置中调整。

## 代码入口

| 位置 | 实现 |
| --- | --- |
| [`firmware/main`](firmware/main)、[`network`](firmware/components/network) | 启动恢复、USB 配网、限时热点、后台 Wi-Fi 扫描、STA 试连与回退、SNTP |
| [`modem`](firmware/components/modem)、[`sms`](firmware/components/sms) | UART 单任务、主动上报分流、SM/ME 补扫与读槽核对、GSM-7/UCS-2、长短信分片 |
| [`mailbox`](firmware/components/mailbox)、[`storage`](firmware/components/storage) | 幂等发件、SIM 指纹绑定、预提交落盘、状态恢复、来信组装、容量管理与审计 |
| [`scheduler`](firmware/components/scheduler) | 定时短信、每日/每周重复、重试配置和执行记录 |
| [`library`](firmware/components/library) | 联系人和短信模板的本地持久化与校验 |
| [`web`](firmware/components/web)、[`webui`](webui) | 板载配网页、完整管理界面、管理员认证、机器 Key、静态资源构建 |
| [`cloud_sync`](firmware/components/cloud_sync)、[`cloud`](cloud)、[`deploy`](deploy) | HTTPS 补传、同步回执、D1 迁移、Access 身份校验、历史查询和穿透配置示例 |
| [`tools`](tools)、[`tests/host`](tests/host) | USB 配置、证书生成、升级与构建检查、模拟设备和回归测试 |

LittleFS 使用追加日志、CRC 和内存偏移索引。整理时在单写锁内复制有效帧并复读校验，利用 LittleFS 的原子重命名切换完整文件。截断尾帧按最后一个完整提交恢复，中段损坏时保留原文件并切为只读。原始数据区必须全空才允许首次自动格式化。串行整理可能延长一次受理的等待时间，需在实板满盘压测中记录。

## 验证

在项目根目录运行。CDN 资源测试会比较实际生成的摘要和固件清单，运行时请保持 `webui/src` 的 JS 和 CSS 为 LF。

```powershell
node --test tests/host/*.test.mjs
python -m pip install -r tools/requirements.txt
python -B tests/host/upgrade_test.py
python -B tests/host/provision_test.py
cmake -S tests/host -B tests/host/build
cmake --build tests/host/build --config Debug
ctest --test-dir tests/host/build -C Debug --output-on-failure
```

Node 用例覆盖真实 Worker 与 SQLite 迁移、身份与读状态、前端渲染与路由、定时短信、资料库、诊断、收件箱/发件箱与操作日志分页和静态资源摘要；`upgrade_test.py` 覆盖升级包的校验和、分区表比对与启动槽判断。有可用 Chromium 的环境可设置 `CHROME_BIN` 后运行 `node tests/host/ui-browser.mjs`，覆盖 1440、390 和 320 像素布局、来信回复、分段预览、发件详情及 Key 签发。主机 C 测试覆盖 PDU 向量、AT 分流、提交边界、日志 CRC 和云回执。

没有完整 ESP-IDF 构建环境时，可用 `python tools/check_sdk.py --sdk <SDK 目录> --gcc <RISC-V GCC 路径>` 对产品 C 翻译单元做目标检查。`--sdk` 指向包含 `dio_qspi/include/sdkconfig.h` 的 ESP-IDF 5.5.4 头文件目录（例如 Arduino ESP32-C3 板包内的 SDK），加 `--clang-tidy` 可只做静态检查、不启动 GCC。本机执行结果及实板待验项见[验证记录](docs/verification.md)。

## 文档索引

| 文档 | 内容 |
| --- | --- |
| [设备配网与现场恢复](docs/provisioning.md) | 备份原厂 Flash、首次安装、保留配置升级、设备证书、热点与 USB 配网、找回管理员 |
| [部署指南](docs/deployment.md) | 静态资源发布、Worker 与 D1、Access 校验、Tunnel 回源、上板验收 |
| [Cloudflare pubapp.dev 部署手册](docs/cloudflare-pubapp-dev.md) | 按域名逐步上线，含无开发板的云端验收 |
| [REST 接口](docs/api/phase1.openapi.yaml) | 发件、状态、收件、定时任务、资料库、备份和诊断的 OpenAPI 契约 |
| [验证记录](docs/verification.md) | 已完成的源码级验证、覆盖范围与仍需实板实测的项 |
| [代码与功能评审](docs/project-review-2026-12-02.md) | 2026-12-02 基线 `d632572` 的问题清单与后续建议 |
| [短信转发设计方案](docs/sms-forwarding.md) | 未实现的转发功能设计草案与验收用例 |
| [一期开发计划](WiFi-4G短信网关一期开发计划.md) | 需求范围、数据模型、API 契约和 T01～T20 验收 |
| [开发板开发方案](WiFi-4G开发板开发方案.md) | 板面标识、排孔接线、首上电顺序与联调排查 |
