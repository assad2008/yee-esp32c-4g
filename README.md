# 4gwifi 短信网关

ESP32-C3 负责 Wi-Fi、局域网管理、短信队列与本地存储。ML307A 通过 UART1 收发 PDU 短信。设备可以经 Wi-Fi 将收件历史同步到 Cloudflare Worker 和 D1。首板为 v5.1_261004，4 MiB Flash。

## 开始使用

| 我想做什么 | 入口 |
| --- | --- |
| 用手机给开发板配网、设置管理员、找回热点 | [设备配网与现场恢复](docs/provisioning.md) |
| 部署完整版管理界面、云端历史或远程发件 | [部署指南](docs/deployment.md) |
| 从业务系统发短信或查询发送结果 | [REST 接口](docs/api/phase1.openapi.yaml) 和下方调用示例 |
| 查看需求、引脚和硬件验收条件 | [一期开发计划](WiFi-4G短信网关一期开发计划.md) |

### 在电脑上预览管理界面

在项目根目录运行 `node tools/preview.mjs`，用浏览器打开 `http://127.0.0.1:4173/`。该入口使用本机内存里的模拟设备，可以查看来信、回复、提交任务和签发演示 Key。刷新浏览器保留当前模拟进程的数据，停止进程后清空。真实设备可从同一局域网打开 `http://设备IP/`。

### 构建固件和前端

使用 Node.js 24 和 ESP-IDF 5.5.4 PowerShell。首次固件构建需要 ESP-IDF Component Manager 取得 LittleFS 与 mDNS 依赖。前端构建使用 Node 标准库。

```powershell
node webui/build.mjs --pin
node --test tests/host/*.test.mjs
cd firmware
idf.py set-target esp32c3
idf.py build
idf.py size-components
(Get-Item build/wifi4g_gateway.bin).Length
```

单个应用槽大小为 1,703,936 字节。构建命令生成镜像和分区表。首次写板前请按配网指南备份原厂 4 MiB Flash。Wi-Fi 管理独立于 SIM，现场可以先完成认领和界面配置。

### 通过 API 发一条短信

管理员在系统设置中按业务系统签发 Key。同一业务事件重试时，沿用相同的 `Idempotency-Key`、号码和正文。机器 Key 只能发件和查询本调用方任务。局域网调用示例需要把环境变量设置为本设备的实际值。

```powershell
$headers = @{ Authorization = "Bearer $env:SMS_DEVICE_TOKEN"; 'Idempotency-Key' = $env:SMS_EVENT_ID }
$payload = @{ to = $env:SMS_TEST_PHONE; text = '设备联调，请回复收到。' } | ConvertTo-Json -Compress
$job = Invoke-RestMethod -Method Post -Uri "$env:SMS_BASE_URL/api/v1/outbox" -Headers $headers -ContentType 'application/json; charset=utf-8' -Body ([Text.Encoding]::UTF8.GetBytes($payload))
Invoke-RestMethod -Uri "$env:SMS_BASE_URL/api/v1/outbox/$($job.id)" -Headers @{ Authorization = $headers.Authorization }
```

新任务返回 HTTP 202。相同请求重放返回 200 和原 ID，内容冲突返回 409。`submitted` 表示模组已提交给运营商。`partial` 或 `unknown` 需要核实分片和接收手机，自动化调用方应停止重发。设备总量默认每分钟 5 段、滚动 24 小时 50 段，每个机器调用方另限 3 段和 30 段。管理员可在设置中调整。

## 代码入口

| 位置 | 实现 |
| --- | --- |
| `firmware/main`、`components/network` | 启动恢复、USB 初始化、限时 AP、候选 STA 试连与回退、mDNS、SNTP |
| `firmware/components/modem`、`sms` | UART 单任务、主动上报分流、SM/ME 补扫与读槽核对、GSM-7/UCS-2、长短信分片 |
| `firmware/components/mailbox`、`storage` | 幂等发件、SIM 指纹绑定、预提交落盘、状态恢复、收件组装、容量管理与审计 |
| `firmware/components/web`、`webui` | 板上配网及离线基础页、管理员与机器认证、移动端管理、带摘要的静态发布物 |
| `firmware/components/cloud_sync`、`cloud` | HTTPS 补传、内容摘要与状态回执、D1 迁移、管理员身份验证、历史查询 |
| `tools`、`tests/host` | USB 配置、证书生成、构建检查、模拟设备和回归测试 |

LittleFS 使用追加日志、CRC 和内存偏移索引。整理时在单写锁内复制有效帧并复读校验，利用 LittleFS 的原子重命名切换完整文件。截断尾帧按最后一个完整提交恢复，中段损坏时保留原文件并切为只读。原始数据区必须全空才允许首次自动格式化。串行整理可能延长一次受理的等待时间，需在实板满盘压测中记录。

## 验证

```powershell
node --test tests/host/*.test.mjs
python -m pip install -r tools/requirements.txt
python tests/host/provision_test.py
cmake -S tests/host -B tests/host/build
cmake --build tests/host/build --config Debug
ctest --test-dir tests/host/build -C Debug --output-on-failure
```

有可用 Chromium 的环境可设置 `CHROME_BIN` 后运行 `node tests/host/ui-browser.mjs`。脚本覆盖 1440、390 和 320 像素布局、来信回复、分段预览、发件详情及 Key 签发。主机 C 测试覆盖 PDU 向量、AT 分流、提交边界、日志 CRC 和云回执。本机执行结果及实板待验项见[验证记录](docs/verification.md)。
