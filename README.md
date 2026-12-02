# YeeESP32C4G 短信网关

基于 ESP32-C3 和 ML307A 的短信网关。ESP32-C3 通过 Wi-Fi 提供网页管理和 REST API，ML307A 通过 UART1 以 PDU 模式收发短信。设备将来信和发件队列保存在本地。配置 Cloudflare Worker 和 D1 后，设备在网络恢复时补传待同步的来信。上报地址、设备 ID、令牌、历史页地址及穿透入口可在「系统设置」中维护，也可继续使用 USB 配网工具写入。管理员可在「系统设置 → 云同步策略」开启蜂窝同步，让设备在 Wi-Fi 未取得 IP 时使用 SIM 卡流量。管理员还可以创建一次性、每日或每周重复的定时短信，到点后自动加入发件队列，并保留执行记录；联系人和短信模板可在本机维护，配置支持备份与恢复。发件箱可接收运营商送达回执，设备信息页提供 DNS/TCP/TLS 网络探测和近期信号历史。当前板卡配置为 v5.1_261004，Flash 容量为 4 MiB。

## 开始使用

| 我想做什么 | 入口 |
| --- | --- |
| 烧录固件、通过 USB 或手机配网、恢复管理员密码 | [设备配网与现场恢复](docs/provisioning.md) |
| 部署 CDN 资源、云端历史、远程管理或远程发件 | [部署指南](docs/deployment.md) |
| 从业务系统发短信或查询发送结果 | [REST 接口](docs/api/phase1.openapi.yaml)和下方调用示例 |
| 查看需求、引脚和硬件验收条件 | [一期开发计划](WiFi-4G短信网关一期开发计划.md) |

### 烧录固件

首次写板前，按[配网指南](docs/provisioning.md#1-首次安装固件)备份原厂 4 MiB Flash。下面的串口示例使用 `COM8`，请在 Windows 设备管理器中核对实际端口。烧录或运行 USB 工具前，先关闭串口监视器。

- **升级已配置的设备**。从 [GitHub Actions](https://github.com/assad2008/yee-esp32c-4g/actions/workflows/firmware.yml) 下载 `4gwifi-esp32c3-upgrade`，解压后在包内执行下面的命令。工具会校验文件、设备分区表与启动槽，只写应用区，保留配网、管理员密码、Key、SIM 绑定和短信数据。

  ```powershell
  python -m pip install "esptool>=5.7,<6"
  python .\upgrade.py --port COM8
  ```

- **首次安装 CI 固件**。从 Actions 下载 `4gwifi-esp32c3-first-install`，在镜像目录用 `Get-FileHash -Algorithm SHA256 .\merged-binary.bin` 核对同包的 `SHA256SUMS`。以下命令会覆盖镜像范围内的配置区，仅用于首次安装。

  ```powershell
  python -m esptool --chip esp32c3 --port COM8 write-flash 0x0 .\merged-binary.bin
  ```

- **使用本机构建的固件**。首次安装从 `firmware` 目录执行 `idf.py -p COM8 flash`。已有设备的升级见[配网指南](docs/provisioning.md#11-升级已配置的设备)。

### 配网与登录

准备一条支持数据传输的 USB 线和 2.4 GHz Wi-Fi。在项目根目录安装 USB 工具依赖后，可以选择直接通过 USB 配网，或让手机连接设备热点进行配网。烧录后可先配网和登录，短信联调时再插入已开通短信的 SIM 卡。当前固件已关闭 WPA3 和 IPv6，请使用 WPA2 或开放网络，并通过 IPv4 地址访问。

```powershell
python -m pip install -r tools/requirements.txt
python tools/provision.py --port COM8 wifi
```

- **USB 配网**。按提示输入 Wi-Fi 名称和密码，成功后打开工具显示的局域网管理地址。连接失败时可加 `--verbose`，查看 Wi-Fi 和 DHCP 日志。设备取得 DHCP 地址后才保存候选网络，试连超时会回退原配置。
- **手机热点配网**。首次开机自动开放热点。执行 `python tools/provision.py --port COM8 setup` 可重新开启热点并查看随机口令。手机连接 `4gwifi-xxxx` 后，手动打开 `http://192.168.4.1/setup`。试连成功后，将手机切回目标 Wi-Fi，再访问设备的局域网 IP。
- **网页登录**。在设备所在局域网打开 `http://设备IP/`。账户固定为 `admin`，首次登录密码为 `123654!`，已有自定义密码时继续使用当前密码。登录后可在设置中修改密码，开启公网入口前须先完成修改。需要局域网 HTTPS 或恢复管理员密码时，按[现场恢复指南](docs/provisioning.md)操作。

| 遇到的问题 | 检查方法 |
| --- | --- |
| Wi-Fi 已连接，网页打不开 | 电脑或手机切到设备所在网络，直接访问 USB 工具显示的 IPv4 地址。检查路由器的客户端隔离设置，确认终端能访问该地址。 |
| 完整管理页加载失败 | 访问设备同源的 `/basic`，可继续收发短信、查询结果和更改配置。 |
| 本地可用，经反向代理提交表单返回 403 | 核对代理是否保留外部 `Host`。需要改写 `Host` 时，按[部署指南](docs/deployment.md#实时管理和业务-api)转发 `Sec-Fetch-Site` 或设置 `X-Forwarded-Host`。 |

### 在电脑上预览管理界面

在项目根目录运行 `node tools/preview.mjs`，打开 `http://127.0.0.1:4173/`。预览默认已登录，可查看模拟来信、回复、提交任务和签发演示 Key。退出后可用 `admin` / `123654!` 重新登录。数据保存在当前进程内存中，停止进程后清空。

## 构建固件和前端

固件使用 ESP-IDF 5.5.4，目标为 `esp32c3`。首次构建时，ESP-IDF Component Manager 会获取 LittleFS 依赖。固件构建会直接嵌入 `webui/src` 中的 JS 和 CSS。

```powershell
cd firmware
idf.py build
idf.py merge-bin
idf.py size-components
(Get-Item build/wifi4g_gateway.bin).Length
```

单个应用槽大小为 1,703,936 字节（`0x1A0000`）。`build/wifi4g_gateway.bin` 是应用镜像，`build/merged-binary.bin` 是包含启动程序、分区表和应用的合并镜像。

发布 CDN 静态资源时，在项目根目录使用 Node.js 24 运行 `node webui/build.mjs --pin`。该命令生成 `webui/dist/`，并同步更新固件和 Worker 引用的资源路径及 SHA-384 摘要。Windows 若将 `webui/src/app.js` 或 `webui/src/app.css` 检出为 CRLF，资源摘要会与仓库记录不同。发布时应使用同一次生成的静态资源和清单来构建固件与部署 Worker；与 GitHub Actions 的 Linux 构建配套发布时，保持源文件为 LF。发布步骤见[部署指南](docs/deployment.md#发布前端)。

## 通过 API 发一条短信

管理员在系统设置中为每个业务系统签发机器 Key。机器 Key 可提交发件并查询本调用方的任务。同一业务事件重试时，沿用相同的 `Idempotency-Key`、号码和正文。调用前请填入设备基址 `SMS_BASE_URL`（末尾无斜杠）、机器 Key `SMS_DEVICE_TOKEN`、业务事件编号 `SMS_EVENT_ID` 和测试手机号 `SMS_TEST_PHONE`。

```powershell
$headers = @{ Authorization = "Bearer $env:SMS_DEVICE_TOKEN"; 'Idempotency-Key' = $env:SMS_EVENT_ID }
$payload = @{ to = $env:SMS_TEST_PHONE; text = '设备联调，请回复收到。' } | ConvertTo-Json -Compress
$job = Invoke-RestMethod -Method Post -Uri "$env:SMS_BASE_URL/api/v1/outbox" -Headers $headers -ContentType 'application/json; charset=utf-8' -Body ([Text.Encoding]::UTF8.GetBytes($payload))
Invoke-RestMethod -Uri "$env:SMS_BASE_URL/api/v1/outbox/$($job.id)" -Headers @{ Authorization = $headers.Authorization }
```

新任务返回 HTTP 202。相同请求重放返回 200 和原 ID，内容冲突返回 409。`submitted` 表示模组已向运营商提交，手机实收需现场核对。遇到 `partial` 或 `unknown` 时先停止自动重发，再核实分片和接收手机。设备默认每分钟最多 5 段、滚动 24 小时最多 50 段，每个机器调用方另限 3 段和 30 段。管理员可在设置中调整。

## 代码入口

| 位置 | 实现 |
| --- | --- |
| [`firmware/main`](firmware/main)、[`network`](firmware/components/network) | 启动恢复、USB 配网、限时热点、后台 Wi-Fi 扫描、STA 试连与回退、SNTP |
| [`modem`](firmware/components/modem)、[`sms`](firmware/components/sms) | UART 单任务、主动上报分流、SM/ME 补扫与读槽核对、GSM-7/UCS-2、长短信分片 |
| [`mailbox`](firmware/components/mailbox)、[`storage`](firmware/components/storage) | 幂等发件、SIM 指纹绑定、预提交落盘、状态恢复、来信组装、容量管理与审计 |
| [`scheduler`](firmware/components/scheduler) | 定时短信、每日/每周重复、重试配置和执行记录 |
| [`library`](firmware/components/library) | 联系人和短信模板的本地持久化与校验 |
| [`web`](firmware/components/web)、[`webui`](webui) | 板载配网页和管理界面、管理员认证、机器 Key、静态资源构建 |
| [`cloud_sync`](firmware/components/cloud_sync)、[`cloud`](cloud)、[`deploy`](deploy) | HTTPS 补传、同步回执、D1 迁移、Access 身份校验、历史查询和穿透配置示例 |
| [`tools`](tools)、[`tests/host`](tests/host) | USB 配置、证书生成、构建检查、模拟设备和回归测试 |

LittleFS 使用追加日志、CRC 和内存偏移索引。整理时在单写锁内复制有效帧并复读校验，利用 LittleFS 的原子重命名切换完整文件。截断尾帧按最后一个完整提交恢复，中段损坏时保留原文件并切为只读。原始数据区必须全空才允许首次自动格式化。串行整理可能延长一次受理的等待时间，需在实板满盘压测中记录。

## 验证

在项目根目录运行。CDN 资源测试会比较实际生成的摘要和固件清单，运行时请保持 `webui/src` 的 JS 和 CSS 为 LF。

```powershell
node --test tests/host/*.test.mjs
python -m pip install -r tools/requirements.txt
python tests/host/provision_test.py
cmake -S tests/host -B tests/host/build
cmake --build tests/host/build --config Debug
ctest --test-dir tests/host/build -C Debug --output-on-failure
```

有可用 Chromium 的环境可设置 `CHROME_BIN` 后运行 `node tests/host/ui-browser.mjs`。脚本覆盖 1440、390 和 320 像素布局、来信回复、分段预览、发件详情及 Key 签发。主机 C 测试覆盖 PDU 向量、AT 分流、提交边界、日志 CRC 和云回执。本机执行结果及实板待验项见[验证记录](docs/verification.md)。
