# WiFi + 4G 短信网关一期开发计划

项目 `4gwifi`　｜　板卡 `v5.1_261004`　｜　更新于 2026-11-30

**一期交付短信网关。** 给板卡装入已开通短信的 SIM、接通电源并连入 Wi-Fi 后，管理员可从手机或电脑收信、回复、发送和删除短信。业务系统通过 HTTPS API 提交短信并查询结果。外出时可以访问受身份验证保护的板上服务，开发板关机后仍可查到已同步的云端来信。设备监测、屏幕、传感器和 4G 数据备链列入第 10 节，按一期发布镜像的实测余量选择。

**实施路线。** ESP32-C3 运行板上 Web、发件 API 和短信任务，ML307A 负责蜂窝收发。来信先在板上落盘，再经 Wi-Fi 直传 Cloudflare Worker，由 D1 保存历史。完整管理界面的静态资源交给可更换的 CDN，板上保留配网与基础收发页。远程访问板上实时功能使用内网穿透，云端历史可独立访问。首个演示需覆盖手机来信、网页回复、业务 API 发信，以及关闭开发板后仍可查看已同步历史。

**当前代码入口。** 固件、浏览器前端和云端 Worker 已在项目根目录分别建好。第 3.2 节按文件列出已实现部分和下一步接入点；后文功能表、排期和验收用例描述一期目标。

| 先看哪一部分 | 对应章节 |
| --- | --- |
| 判断手上的板子能否开发 | 第 1 节，型号、板内串口和真实短信验证 |
| 接手代码、查模块归属与验证进度 | 第 3.2～3.4 节，实际文件、接口与独立构建入口；第 4 节为一期配网目标 |
| 实现收发、编码、离线缓存和云端历史 | 第 5～6 节，AT、任务状态、板上容量和 Cloudflare D1 同步 |
| 开发管理界面、切换静态资源 CDN、对接业务系统 | 第 7～8 节，基础页面、完整前端发布与 API 示例 |
| 核算可扩展空间、挑选短信以外的功能 | 第 6.3、10 节，单槽余量、维护预留、功能优先级与硬件条件 |
| 部署一期、安排开发与实机验收 | 第 9、11～12 节，远程入口、里程碑、故障注入和交付物 |

## 1. 硬件确认与首个实机试验

### 1.1 实机型号与板内接线

**这块板可以直接运行 Wi-Fi 短信管理网页。** 机主在 Windows 上用 esptool v5.3.0 从 COM8 读到 ESP32-C3 和 4 MB Flash。供方 v5.1 交付页给出了 C3 到蜂窝模组的三根信号线，并将 `MineSunshineone/sms_forwarding` 列为已验证例程，附 `sms_forwarding-1.1.4.zip`。一期可据此建立板型配置。手上这颗模组和这张 SIM 的短信收发能力留给双向实验确认。[供方 v5.1 引脚表](https://my.feishu.cn/wiki/UIK3wQoRKiFccFkwiumccAIynTf#XhXLdtwCZolpduxh7a0c5k4dnfd) · [供方参考例程](https://my.feishu.cn/wiki/UIK3wQoRKiFccFkwiumccAIynTf#T9fZdcs8PoT4cWx9yREck3Ztnnc)

| 部位 | 本板记录 | 依据与开发落点 |
| --- | --- | --- |
| 主控 U4 | **ESP32-C3，QFN32，revision v0.4**。单核，最高 160 MHz，40 MHz 晶振，Wi-Fi 与 BLE 5 | 本机 `flash-id` 输出。编译目标定为 `esp32c3`。 |
| 主控存储 | **XMC 内置 4 MB Flash**。工具报告 Manufacturer `46`、Device `4016` 和 `Detected flash size: 4MB` | 整片为 4,194,304 字节，地址范围 `0x000000–0x3FFFFF`。第 6.3 节按此预算分区。 |
| Type-C 到电脑 | Windows 枚举到乐鑫 `VID_303A / PID_1001`，串口功能 `MI_00` 对应 **COM8**。实机报告 `USB-Serial/JTAG` | 主控下载、日志和调试使用此口。本次只枚举到 C3 侧的 USB 功能。COM8 是否接受 AT 指令取决于板上应用是否提供透传。 |
| 蜂窝模组 U3 | 照片可辨中移物联 **ML307A 系列**。完整后缀、AT 固件和 SIM 注册状态待读取 | 用 `ATI`、`AT+CGMM`、`AT+CGMR` 与实物料号交叉核对。 |
| C3 → ML307 | **GPIO3 / TX** 接模组 `UART0_RXD` | 交付页和 v1.1.4 源码相符。C3 软件端使用 `UART_NUM_1`。 |
| ML307 → C3 | **GPIO4 / RX** 接模组 `UART0_TXD` | 示例使用 **115200、8N1、无硬件流控**。H1 的 `U0TX/U0RX` 单独引出，H2 引出模组 USB 信号。 |
| 模组供电控制 | **GPIO5 / MODEM_EN** 控制板上 `NET_PWR`。示例以高电平维持供电，重新上电时先拉低再拉高 | 工作电平来自参考源码。首次联调优先保持供电、等候并探测 `AT`，记录本机响应时间。 |
| 天线和扩展口 | A2 为板载 Wi-Fi 天线，A4 为板载 4G 天线。A3 为外接 4G 天线座。H3 引出 GPIO0、GPIO1 | 首板沿用板载天线。供方对切换 A3 有 R18 隔离要求。H3 的两根 GPIO 可留给第 10 节的 I²C 状态屏。 |

供方“ESP32”小节的 USB 正负文字与乐鑫指南相反。芯片原生 USB 定义为 **GPIO18 = D−，GPIO19 = D+**。本板 Type-C 已完成握手，日常开发直接使用现有接口，GPIO18/19 留给 USB。[乐鑫 ESP32-C3 USB Serial/JTAG](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/usb-serial-jtag-console.html) · [供方对应小节](https://my.feishu.cn/wiki/UIK3wQoRKiFccFkwiumccAIynTf#YtbDdnTtwoQcJbxoPVQc9qt3nhb)

板面位置见[正面照片](./A.png)、[背面照片](./B.png)和[照片分析初稿](./WiFi-4G开发板开发方案.md)。初稿中主控、Flash、USB 去向和板内串口四项，以本节的实机与同版资料记录为准。

### 1.2 供方示例提供的对照依据

参考资料选取 Git 标签 **v1.1.4**（`e45a9ffa640a`），便于定位同一版引脚、串口行为和发布文件。项目采用自己的 ESP-IDF 工程、API 与数据模型。下表记录外部示例中已观察到的现象，用于首板联调交叉验证。[v1.1.4 源码](https://github.com/MineSunshineone/sms_forwarding/tree/v1.1.4)

| 环节 | v1.1.4 的实际实现 | 对一期的影响 |
| --- | --- | --- |
| 配网与网页 | SoftAP 配网、接入已有 Wi-Fi、局域网 IP 访问、板载 Web 页面和手动发送 | 可作为首板联调的对照。产品的管理会话、配网恢复与 HTTPS 按第 4、8、9 节实现。 |
| 模组驱动 | `idf_modem` 独占 UART1、控制 GPIO5、区分 `>` 提示符与 AT 最终应答 | 用同板资料核对引脚与 AT 交互，再测量本板开机、注册和首封短信的耗时。 |
| 短信接收 | 处理 `+CMTI` 存储索引及 `+CMT` 直接上报，结合 `CMGR` 读取与 `CMGL` 补扫，解码 PDU、合并长短信 | 用实际收到的脱敏短信验证中文、重复上报与分段。项目实现入库、已读、补录和单条删除。 |
| 网页发信 | `POST /sendsms` 接收 URL 编码表单 `phone`、`content`。处理器检查管理员认证与 CSRF，JSON 返回 `success`、`queued`、`message`。之后由短信任务设置 `AT+CMGF=0`，用 `AT+CMGS=<TPDU长度>` 等待 `>`，提交 PDU 和 `0x1A` | 可参考网页到模组的完整路径。`queued=true` 只确认入队，模组提交结果和手机收到的正文须分别验证。 |
| 待发及历史 | RAM 待发队列最多 **3 个**作业。入队响应没有任务 ID。已收到和已发送的历史分别最多 **50 条和 10 条**，保存于 `smsdata` NVS | 对外 API 增加持久化任务、调用方 Key、`Idempotency-Key` 和按 ID 查询，便于业务系统在超时或设备重启后对账。 |
| 中文长度 | 入口按 UTF-8 字节数检查 `text.size() > 300`。示例使用 16 位长短信拼接编号，GSM-7 和 UCS-2 的分段预算分别为 152 个 septet 和 66 个码元 | 本项目沿用第 5.2 节约定的 8 位发送拼接编号，接收兼容两种。界面预览与后端共用编码器，按实际分片数限额。 |

源代码：[串口与引脚](https://github.com/MineSunshineone/sms_forwarding/blob/v1.1.4/components/idf_modem/idf_modem.cpp#L28-L35) · [供电控制](https://github.com/MineSunshineone/sms_forwarding/blob/v1.1.4/components/idf_modem/idf_modem.cpp#L1791-L1809) · [网页发送处理器](https://github.com/MineSunshineone/sms_forwarding/blob/v1.1.4/components/idf_web/idf_web.cpp#L1950-L1969) · [PDU 发送及排队](https://github.com/MineSunshineone/sms_forwarding/blob/v1.1.4/components/idf_sms/idf_sms.cpp#L1213-L1355) · [收发历史容量](https://github.com/MineSunshineone/sms_forwarding/blob/v1.1.4/components/idf_inbox/idf_inbox.cpp#L19-L30)

### 1.3 首板联调与通过条件

| 步骤 | 操作 | 通过条件及当前状态 |
| --- | --- | --- |
| 1. 识别主控与容量 | 在机主 PowerShell 对 COM8 运行 `esptool --no-stub flash-id` | **已完成。** 机主回传的 esptool 输出确认 C3 v0.4 和 4 MB，并在读取后复位。 |
| 2. 留存出厂固件 | 首次改写前读取整片，核对大小、SHA-256 和可识别的分区、应用信息。镜像只覆盖 ESP32-C3 | 预期 **4,194,304 字节**。记录镜像及恢复条件，再决定用现有程序或构建调试固件。 |
| 3. 建立板内 AT 通道 | 若原厂程序提供 AT 调试页或串口透传，先用已有入口。否则在备份后通过 C3 UART1 探测。独立诊断模组时，可按原理图使用 H2 的模组 USB 信号 | 连续 `AT` 返回 `OK`，读取 `ATI`、`AT+CGMM`、`AT+CGMR`。记录模组子型号、固件及响应时间。 |
| 4. 核实 SIM 与短信命令 | 查询 `AT+CPIN?`、`AT+CEREG?`、`AT+CSQ`、`AT+CMGF=?`、`AT+CPMS=?` 和 `AT+CNMI=?` | 记录 SIM 就绪及注册状态、可用存储区和来信通知方式。`+CMGF` 的可选值包含 `0` 时可试 PDU。中移手册对 ML307A-DL 的短信指令列有限制，应核对完整后缀。 |
| 5. 真实双向收发 | 使用本人的测试手机和开通短信的 SIM，通过已有 AT 入口或最小诊断固件读取带唯一编号的中文来信，再用模组向该手机回复该编号 | 留下脱敏 AT 回包和手机实际收到内容的记录，即可结束 M0。自主开发网页的收发验收放在 M4。**本板双向验收待完成。** |

在能打开 COM8 的本机 PowerShell 中，以下命令可读取出厂镜像并核对大小和摘要。读取会短暂复位主控。镜像可能含 Wi-Fi 配置或短信，保存在本机。

```powershell
$esptool = Join-Path $env:LOCALAPPDATA 'Arduino15\packages\esp32\tools\esptool_py\5.3.0\esptool.exe'
$projectDir = 'C:\Users\assad\Desktop\4gwifi'
$imagePath = Join-Path $projectDir ('factory-esp32c3-{0}.bin' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
if (Test-Path -LiteralPath $imagePath) { throw '同名备份已经存在' }
& $esptool --port COM8 read-flash 0 0x400000 $imagePath
if ($LASTEXITCODE -ne 0) { throw '读取未完成，请保留原厂固件' }
if ((Get-Item -LiteralPath $imagePath).Length -ne 4194304) { throw '备份字节数不符' }
Get-FileHash -Algorithm SHA256 -LiteralPath $imagePath
```

实机联调期间，可以用模拟模组先开发 PDU、队列、存储和接口契约。器件与读片手册见[中移 ML307A 硬件手册](https://atta.szlcsc.com/upload/public/pdf/source/20230406/BF59C5863A256C8E10839CD22DD9953C.pdf)、[中移 4G AT 手册第 9 章](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1189/AT_Commands_Reference_Guide_4G_Series_V1.8.1.pdf)及[乐鑫 Flash 读取说明](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/esptool/basic-commands.html#read-flash-contents-read-flash)。

## 2. 总体架构与一期范围

```mermaid
flowchart TD
    Local["局域网手机或电脑"] -->|HTTPS| Web["板上 Web 与 API"]
    Remote["外网管理员或业务程序"] --> Edge["Cloudflare Access"]
    Edge -->|经出站隧道转发| Gateway["局域网常开主机 cloudflared"]
    Gateway -->|HTTPS 回源| Web
    Web --> Sms["短信服务与持久化发件队列"]
    Sms <--> Store["板载 Flash"]
    Store -->|Wi-Fi 主动上传| Worker["云端同步 Worker"]
    Edge -->|管理员查历史| Worker
    Worker --> D1["D1 收件历史"]
    Sms <--> At["独占 UART 的 AT 驱动"]
    At <--> Modem["ML307A 与 SIM 卡"]
```

板端通过 Wi-Fi 出站 HTTPS 上传，Worker 确认 D1 写入后设备才释放已同步的本地缓存。云端历史与实时管理使用不同的访问路径。短信同步和历史查询只需互联网连接；从外网访问板上管理页或发件 API 时，才经过现场的 Tunnel 连接器。手机或电脑直接从 CDN 取样式和脚本，随后向当前页面所属的业务域名请求数据。

| 一期能力 | 具体交付 | 用户看得见的结果 |
| --- | --- | --- |
| Wi-Fi 入网 | 首次配网、自动重连、修改 Wi-Fi 失败回退、现场恢复入口 | 重启后自动上线，可查当前 IP 和连接状态。 |
| 中文短信管理 | 收件箱、未读、详情、回复、删除；撰写、发件箱、结果和失败原因 | 从手机浏览器完成一次完整收发；保留中文、换行和长短信顺序。 |
| 云端收件箱 | ESP32 主动上传、D1 去重保存、断网补传、管理员历史检索 | 现场电脑关机仍能上传；开发板关机时仍可查已同步短信。 |
| 外部发送 API | 单号码提交、中文内容、持久化队列、幂等键、按编号查询 | PHP、Python、PowerShell 等调用方均可接入，网络重试有确定结果。 |
| 远程访问 | 一个管理域名、一个程序调用域名，共用同一台设备与同一套业务逻辑 | 关闭手机 Wi-Fi 后仍可访问，管理员和程序分别验身份。 |
| 运维 | 状态页、API Key 创建和撤销、用量限制、脱敏错误记录 | 可区分 Wi-Fi 掉线、SIM 不可用、网络未注册、队列满、Flash 不足等原因。 |

一期按**单台设备、单张 SIM、一个管理员、多个独立 API 调用方**设计。近期缓存、待发任务和配置保存在设备本地，收到的短信历史保存在 D1。第 6.4～6.5 节规定存储与同步，第 7.1 节规定静态资源 CDN 和离线入口，第 10 节列出后续扩展。

## 3. 技术栈、工程目录与职责

### 3.1 技术选择

| 层 | 建议实现 | 选择依据 |
| --- | --- | --- |
| 固件 | ESP32-C3、ESP-IDF、C17、FreeRTOS。Windows 使用 VS Code 和 ESP-IDF PowerShell | 自有工程以 ESP-IDF 5.5.4 为当前基线。升级补丁时重跑 AT、Wi-Fi、HTTPS 和镜像大小回归。 |
| Web | `esp_https_server` 提供同源 JSON API、小型入口和基础版。完整管理界面由浏览器从可配置的 HTTPS CDN 加载，默认 Cloudflare Pages | 配网和基本收发可在无外网时使用，大型 JS、CSS、图标由 CDN 分发。 |
| 模组 | ML307A 使用 AT 固件；核心收发采用 PDU 模式；本板固件负责 UTF-8 与短信编码的转换 | 可明确处理中文、分片、状态上报和发送回执。驱动仅实现实际用到的 AT 流程。 |
| 数据 | NVS 存低频配置，LittleFS 存离线来信与发件状态。设备同步组件经 HTTPS 调用 Cloudflare Worker，Worker 通过 `DB` 绑定写入 D1 | 长期收件历史移到云端。云端故障时先在板上保存，按字节管理容量。 |
| 穿透 | Cloudflare Tunnel + Access；连接器运行在能访问板卡的 Windows/Linux 常开主机或兼容 NAS | 固件只提供标准 HTTPS 服务，现场更换隧道方式时，短信驱动和 API 保持同一契约。 |

平台资料见[乐鑫 Wi-Fi 指南](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/api-guides/wifi.html)、[HTTPS Server](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/protocols/esp_https_server.html)、[文件系统选择](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/api-guides/file-system-considerations.html)和[LittleFS 组件](https://components.espressif.com/components/joltwallet/littlefs)。

### 3.2 项目中已经建立的代码架构

本工程按一期业务边界从空目录组织。固件使用 ESP-IDF 原生 C 组件，Web 静态资源和 Worker 分别独立构建。供方 GitHub 例程只用来核对板型接线、AT 行为和容量参照；工程依赖、文件组织、固件入口、数据格式及 HTTP 协议由 `4gwifi` 自行维护。开发入口见 [项目 README](./README.md)。

| 代码位置 | 当前实现与职责 | 下一步接入点 |
| --- | --- | --- |
| [firmware/main/app_main.c](./firmware/main/app_main.c) | 固件装配入口，先启动模组只读探测，再初始化配置、STA 和可选 HTTPS。缺少配置保留串口诊断。 | 认领、日志恢复完成后再启用消费者和发件队列。 |
| [board/board_profile.c](./firmware/components/board/board_profile.c) | 唯一的首板型号与模组 UART、TX、RX、供电电平定义。 | 新板型增加板级描述，模组任务继续接收同一结构。 |
| [network/wifi_manager.c](./firmware/components/network/wifi_manager.c) | 读取启动入口传入的站点参数，管理 STA、获得 IP、掉线与退避重连。 | M1 加限时配网热点、候选网络试连和回退、可信校时。 |
| [modem/at_stream.c](./firmware/components/modem/at_stream.c) 与 [modem_probe.c](./firmware/components/modem/modem_probe.c) | UART1 由一个任务持有，按任意字节块识别 `>`、终止码、消息引用、存储通知及直报 PDU。当前只下发信号、SIM、注册、编码能力等只读查询。 | M0 保存本板能力证据，M2 增加读槽、核对清理与真实分片提交适配器。 |
| [sms/send_part.c](./firmware/components/sms/send_part.c) | 分片控制逻辑通过 `gw_send_ports_t` 调用“准备 PDU、持久化、单次提交、重新同步”，恢复时将已准备提交的分片列为结果待核实。 | 在此组件增加 PDU 编解码、收件重组、队列协调；模组响应和持久化均由适配器提供。 |
| [storage/config_store.c](./firmware/components/storage/config_store.c) 与 [journal_frame.c](./firmware/components/storage/journal_frame.c) | 读取自有 NVS 命名空间 `gw_config`。日志帧定义版本、长度、序号、类型及 CRC，解码能区分截断尾帧和损坏帧。 | M3 实现 LittleFS 单写者、同步写入、重放和压缩，持久化完成后才应答新任务。 |
| [runtime_status/runtime_status.c](./firmware/components/runtime_status/runtime_status.c) | 由 Wi-Fi 和模组分别更新就绪标志，读者一次取得一致快照。`modem_responding` 表示探测有应答，`sms_tx_ready` 单独表示具备发件条件。 | 状态页、未来 OLED 和设备心跳可共用快照；读状态无需占用 UART。 |
| [web/gateway_web.c](./firmware/components/web/gateway_web.c) | 有证书和私钥时启动 HTTPS，提供 `/`、`/basic` 和受保护的 `/api/v1/status`。管理员会话回调未接入时状态路由返回 `503 ADMIN_NOT_READY`。 | M1 接入认领和会话，M3 注册 `/outbox` 并接入短信服务，M4 扩展收件与管理页面。 |
| [cloud_sync/sync_receipt.c](./firmware/components/cloud_sync/sync_receipt.c) | 检查设备收到的 `stored` 回执是否与本机消息 ID、版本、SHA-256 完全相符。 | M3a 增加本地待办扫描、分批 HTTPS 上传、失败退避与确认落盘。 |
| [webui/build.mjs](./webui/build.mjs) 与 [webui/src/app.js](./webui/src/app.js) | Node 构建带摘要的 JS/CSS 和发布清单。固件只编入基础 HTML 与路径/SRI 常量。浏览器向同源业务域取状态。 | M4 在同一前端加入收件、发件、设置和 CDN 候选源切换。 |
| [cloud/worker/index.mjs](./cloud/worker/index.mjs)、[inbox.mjs](./cloud/worker/inbox.mjs)、[0001_inbox.sql](./cloud/migrations/0001_inbox.sql) | Worker 已连接设备鉴权、数据校验、内容版本写入、读状态和删除。D1 迁移在本地 SQLite 测试中实际执行；代码使用 `DB.batch()`。 | M3a 在测试账户验证 D1 绑定并接入板端上传，另为管理员历史页实现 Access 验证和按设备授权。 |
| [分区表](./firmware/partitions/gateway_4m.csv)、[OpenAPI](./docs/api/phase1.openapi.yaml)、[Tunnel 模板](./deploy/tunnel/config.example.yml) | 自有 4 MiB 分区，OpenAPI 逐路由注明实现阶段，隧道模板只列部署参数与可转发路径。 | 正式刷机、建库、绑定域名及上公网跟随各自里程碑。 |
| [固件核心测试](./tests/host/core_test.c)、[云端测试](./tests/host/cloud.test.mjs)、[固件检查工具](./tools/check_sdk.py) | 测试直接引用产品源码。边界样本放 `tests/fixtures/`，CDN 摘要和分区也有独立回归。 | 真机脱敏样本在 M0/M2 取得后加入；CMake 主机测试不接串口。 |

**现在怎样运行。** 在根目录执行 `node --test tests/host/cloud.test.mjs tests/host/assets.test.mjs tests/host/layout.test.mjs` 可运行 6 组测试。`node webui/build.mjs` 输出 `webui/dist/`；更改前端源文件后使用 `--pin` 更新固件清单。完整 ESP-IDF 5.5.4 环境从 `firmware/` 运行 `idf.py set-target esp32c3`、`idf.py build`。硬件首用、编译和验证命令见 [README](./README.md)。

**本次验证范围。** 6 组 Node 测试通过，覆盖设备鉴权、SQLite 迁移、内容及状态乱序、先删后传、固定摘要、静态资源完整性和双槽分区。4 MB 分区表通过乐鑫分区工具校验。固件源文件与 C 测试入口使用本机 IDF 5.5.4 头文件按 RISC-V 目标通过 Clang 静态检查。当前会话的 GNU 交叉编译器启动时报 Windows 错误 623，亦缺少完整 `idf.py` 环境；正式应用镜像、主机 C 测试的运行结果及真机双向收发仍待验证。架构阶段的 `/basic` 是本地联调页，真实发件路由尚未注册。第 4～9 节定义一期完成时的行为。
### 3.3 并发与调用关系

- **Web 处理器**完成认证、输入校验和一次有时限的持久化请求。任务保存后立即返回编号。它不等待运营商回执，收件箱查询也不触发现场 AT 扫描。
- **短信服务**是网页与外部 API 共用的入口。核心操作为 `enqueueSend`、`getOutboxStatus`、`listInbox`、`markRead`、`deleteMessage`。业务规则、权限归属和幂等检查在服务层统一执行。
- **模组任务**是唯一 UART 所有者，同一时间只执行一个 AT 事务。持续读取 UART，将 `+CMTI`、`+CMT` 等主动通知从当前请求的回包中分离。超时后先恢复 AT 同步，再接受下一条命令，防止迟到的 `OK` 命中下一次发送。
- **存储写入**走同一个串行入口。入站短信、发件分片和幂等记录共用提交机制。持久化成功后才分发 `sms.received`、`sms.send_state_changed`。Wi-Fi 变化由 `network.changed` 通知。事件带稳定 ID，回调只排队。
- **云同步任务**从已落盘的待办取数，启动和重连时重扫。UART 接收循环只收字节、识别帧和投递事件。等云回执、握手、刷新屏幕或整理文件时一直保留串口接收能力。队列拥塞时优先处理在途分片结果与来信落盘，合并重复的信号/页面刷新，延后云补传。模组存储型来信在缓冲溢出后启动补扫，直接上报型记录可观察的溢出次数。


### 3.4 按业务链路接线

| 链路 | 代码如何衔接 | 接下来从哪里开始 |
| --- | --- | --- |
| 板上启动与监测 | `app_main` 传入 `gw_board_v51` → 模组任务独占 UART；网络与模组分别上报 `runtime_status` → 授权后的状态路由读取快照。 | 新增屏幕只读快照，在独立任务刷新。传感器新增驱动、处理采样和上报；不在短信或 HTTP 回调读外设。 |
| 板上发短信 | 目标路径为管理员网页/业务 API → 身份与幂等 → 单写者持久受理 → 短信任务调用已实现的 `gw_send_part` → 独占 UART。 | M2 接 `stage_pdu` 与 `commit_once`，M3 接 `persist` 的同步落盘及 `Idempotency-Key`，两端齐备后再开放 POST。 |
| 收件归档 | 目标路径为 UART 通知 → 读取和重组 → 本地入箱及待同步 → Worker → D1。当前 Worker 写入与状态变更可直接用构造来信验证。 | 板端发出同一消息不同版本时，云回执先交 `gw_sync_accept_stored`；只允许当前版本获得本地归档确认。 |
| CDN 页面 | `webui/build.mjs` 生成资源与摘要 → 发布到配置的 HTTPS 基址 → 浏览器加载 → 调用当前页面同源 API。 | 一期迭代页面时更新同版摘要、保留旧资源；短信正文始终通过业务域传输。 |

## 4. 首次配网、启动与离线行为

1. **首次上电。** 现场调试口输出设备短 ID、随机热点口令和一次性认领码。建议热点 `4gwifi-xxxx` 每次开放 10 分钟，超时关闭，可在本机重新开启。配网入口仅提供选网、提交凭据和试连结果。AP 与 STA 并存期间按连接进入的本地接口限制路由，避免 AP 客户端借管理域名访问收件箱、发信或签发 Key。
2. **接入路由器。** 已确认的 ESP32-C3 首版使用 2.4 GHz 个人 Wi-Fi。候选凭据先试连，60 秒内收到 `IP_EVENT_STA_GOT_IP` 后提交并关闭热点，失败回退旧配置。将 DHCP 成功、可访问局域网、校时完成、能访问 Worker 分开显示。DNS、互联网或 D1 故障时保持已连局域网。
3. **首次管理。** 按第 9.1 节通过可信 USB 通道配置设备证书、将本地 CA 公钥证书装入管理电脑或手机。证书 SAN 覆盖实际使用的管理主机名及配网 HTTPS 入口。局域网浏览器凭一次性认领码设置管理员密码，原子写入“已认领”并作废该码。重启不再次开放认领。管理员可将 DHCP 地址保留并绑定内网主机名。
4. **正常启动。** 先重放存储、恢复待办，再分别启动 Wi-Fi 与模组。Wi-Fi 失败按有上限的退避重连；蜂窝注册失败时仍可登录和查本机历史。尚无可信 UTC 时继续收信、记录序号；对外 TLS 同步等待可验证证书有效期，重启后时间不明的旧发件按第 5.3 节冻结。`/api/v1/status` 分别返回配网、蜂窝短信和云同步状态。
5. **现场恢复。** 只有首次启动或现场操作才能打开限时配网，普通断网不重新开放热点。重新配网和恢复管理员身份分别操作，二者均保留短信。管理员恢复需物理调试口验证并撤销已有会话。现场按键待原理图和启动绑带时序验证后启用。清空历史另走显式确认的恢复出厂流程。

| 故障 | 设备继续提供的能力 | 恢复动作 |
| --- | --- | --- |
| 路由器有局域网、外网中断 | 在已认领设备的局域网 `/basic` 修改配置、查看近期短信并收发；来信落盘待传 | 联网后补传 D1 并恢复 CDN 和隧道。首次配网热点只提供配网入口。 |
| Wi-Fi 完全断开 | 蜂窝已注册且存储可写时，继续接收短信并处理已受理发件 | 重连后按未确认消息 ID 补传；云端仍可查此前已同步的记录。 |
| SIM 丢失或短信能力不支持 | 管理、查看历史、Wi-Fi 设置可用 | 发信请求返回具体不可用原因；重新识别 SIM 后检查原队列绑定的卡。 |
| 单独关闭穿透主机 | 板上局域网、蜂窝收发、ESP 直传 D1 及云端历史仍可用 | 隧道恢复后可再次从公网访问板上实时管理及发件 API。 |

**状态页的判断依据。** `GET /api/v1/status` 只对管理员开放，分别给出 `wifi_has_ip`、`sim_ready`、`cell_registered`、`sms_rx_ready`、`sms_tx_ready`、`time_trusted`、`cloud_pending`、`last_cloud_ack_at` 和 `storage_writable`。收件就绪需具备已验证的读槽/直报模式和可落盘空间；发件就绪需匹配 SIM、短信能力和蜂窝注册。两者独立于 Worker。页面可据此给出“可现场收发，云端待补传”或“可查历史，当前不能发信”，运维人员能直接定位需要恢复的环节。

## 5. 短信服务设计

### 5.1 初始化与短信接收

1. **探测。** 启动时读型号、SIM 状态和注册状态；测试 `AT+CMGF=?`、`AT+CPMS=?`、`AT+CNMI=?`。实测支持后设置 `AT+CMGF=0` 并读回工作配置。若探测支持 `ATE0`，关闭回显以简化正文提示和终止码解析；解析器仍覆盖带回显的上电样本。记录本模组可用的存储区及来信通知方式，模组复位后重新配置。
2. **优先让模组暂存来信。** 收到 `+CMTI: "<存储区>",<索引>` 后选择正确的存储区，执行 `AT+CMGR=<索引>` 读 PDU。若型号对所选存储区只直接上报 `+CMT`，则解析随后的 PDU；若支持“只存储”，可定时扫描补录。存储与通知组合以实测为准，特别留意 `SM` 和 `ME` 的差异。
3. **先保存，再释放模组槽位。** 持久化 PDU/分片、来源卡标识、存储区、索引和 PDU 摘要，成功后才清理对应槽位。清理前重新核对当前卡及槽位 PDU，防止索引复用后误删新信。启动、模组复位和通知丢失后，用 `AT+CMGL=?` 确认此固件的列举参数，补扫已读与未读记录；清理时仅对已核对的单个索引执行 `AT+CMGD=<索引>`。这样可避免“读出后、写入前”断电造成漏信。
4. **正确去重。** 槽位确认记录用于识别同一条短信的重放；同一号码先后发来相同正文仍可产生两封信。直接上报时用完整 PDU、发送时间与短期窗口识别可判定的重放。纯直接上报且模组没有持久副本时，掉电期间存在丢信窗口，需在板型能力和验收报告中记录。
5. **处理长短信。** 以 SIM 标识、发送人、拼接引用及其位宽、总片数、编码和时间窗口匹配，按分片序号组装。相同序号且 PDU 相同视为重放，同序号内容冲突另存待核对。建议以首片到达为起点，5 分钟仍缺片即显示“已收 2/3 段”及缺失序号，24 小时内迟到的有效片沿用同一 `message_id`，每次可见内容变化只递增一次 `content_version`。窗口结束后保留不完整记录并释放活跃组装位置，之后到来的孤片以独立的残片记录呈现。有重启且时长无法判断时，保留未决分组，待可信时间或人工核对；不凭相同的 8 位引用跨窗口强行拼接。
6. **限制组装占用。** 首板先按 8 个活跃长短信组试验，上限还受第 6.4 节的分片字节预算约束。保存序号和原片偏移，按需读取和拼接。已知模组槽位承载的第 9 组先保留在模组，释放空间后补扫。直接上报型在无法继续保存时记录计数和时间，状态页提示检查接收完整性。对无法解码的二进制或异常 PDU 保留有界诊断信息并标记类型，页面按纯文本显示。

`+CMTI`、`+CMT`、PDU 读取及发送流程的参考是[中移 AT 手册第 9 章](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1189/AT_Commands_Reference_Guide_4G_Series_V1.8.1.pdf)和[ML307A 短信示例](https://www.scribd.com/document/1002319603/ML307A-%E9%80%9A%E4%BF%A1%E6%B5%81%E7%A4%BA%E4%BE%8B)。

### 5.2 中文、英文与分段预览

Web/API 一律输入 UTF-8。号码在服务端规范化为国际格式；国内 11 位手机号在默认地区为中国时可规范化为 `+86` 格式。首版收件保留运营商短号码和字母发件人原文，只有可发送的目的号码才出现“回复”操作。一次请求只对应一个收件号码。

| 内容 | 编码和预览口径 |
| --- | --- |
| GSM 默认字母表可表示的正文 | GSM-7。单段最多 160 个 septet；`^`、`{`、`€` 等扩展符占两个。分段时不拆开转义字符。 |
| 中文和其他可用 UCS-2 表示的正文 | 采用 UCS-2。无拼接头时每段最多 70 个 16 位字符。首版对需代理对的字符（如部分 emoji）返回可定位的错误，避免静默丢字。 |
| 长短信 | 首版发信统一用 8 位拼接引用，6 字节拼接头下 GSM-7 通常每段 153 个 septet，UCS-2 每段 67 个字符。收信兼容 8 位和 16 位引用，按收到的头部实际长度解析。 |

网页在提交前显示段数和可能的计费段数，预览接口和发信使用同一套编码实现。例如，70 个普通汉字为 1 段，71 个为 2 段。建议首板默认单次发送最多 3 段，可根据配置调整；收信按单独的重组内存和存储预算处理。运营商实际计费按 SIM 套餐执行。[短信分段与编码参考](https://www.twilio.com/docs/glossary/what-sms-character-limit)

### 5.3 发件队列、状态与断电处理

**提交一条短信。** 验证身份、号码和正文 → 查幂等记录 → 校验本次新任务的限额、SIM 能力和队列空间 → 将任务、规范化内容、分片信息与幂等键在同一记录中写入并同步 → 返回 `202` 和任务 ID。网页点击发送和外部 API 执行相同流程。

**通过模组发一段。** 发送 `AT+CMGS=<TPDU字节数>`，长度排除 SMSC 地址字段。解析器按字节识别可能不带换行的 `>`，正文输入期间仍识别来信通知及其后续 PDU。发出结束字节 `0x1A` 前，先把本分片“即将提交”同步到 Flash。收到 `+CMGS: <mr>` 与最终 `OK` 后保存已提交和消息引用，再推进下一片。[中移 AT 手册第 9.12～9.14 节](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1189/AT_Commands_Reference_Guide_4G_Series_V1.8.1.pdf)

| 中断发生的位置 | 队列与 UART 如何恢复 |
| --- | --- |
| 还没发送 `0x1A`，且程序能证明未提交 | 若已进入正文提示，用本机已验证的 ESC 退出输入态。隔离旧回包，用带特征响应的只读探测（如 `AT+CSQ` 的 `+CSQ` 行及终止码）重新同步，再决定是否在期限内重试。 |
| 下发 `0x1A` 后超时，或重启时只有“即将提交”记录 | 将该片置为 `unknown`，停止整单后续片。若先收到 `+CMGS: <mr>` 却丢了最终 `OK`，保存 `mr` 和阶段供核实，不自动重发。迟到的裸 `OK` 不得结算下一单。 |
| 收到明确拒绝，或在多片任务中断网 | 按已知提交片、明确失败片和不明片分别记账。仅在能够证明该片未提交时进入可恢复等待；永久性错误结束任务。错误分类由 M0/M2 的实机回包固化。 |

建议初始超时为普通 `AT` 探测 2 秒、等 `>` 5 秒、等提交终止码 90 秒，均以单调时钟计时，由真机记录校准。解析器遇到交错的 `+CMTI` 只把读槽动作排入队列，等当前事务退出再执行 `CMGR`。先尝试有界的串口重同步，反复失败进入故障状态并保留证据。

| API 状态 | 页面文案 | 进入条件与后续动作 |
| --- | --- | --- |
| `queued` | 排队中 | 已持久化，等待串口。安全恢复后可继续。 |
| `waiting_network` | 等待中，显示具体原因 | `hold_reason` 区分同卡搜网、待原 SIM、重启后期限待核实。只有前者在原期限内自动等候注册；后两者按下文解除。 |
| `sending` | 正在发送 | 逐片记录开始、提交和模组引用；串口互斥。 |
| `submitted` | 已提交运营商 | 所有分片均收到模组提交成功回包。送达状态独立表达，未收到可信送达报告时显示“等待运营商回执”。 |
| `failed` / `expired` | 发送失败 / 等待超时 | 明确被拒且没有成功或不明分片，或等待到期且全部未提交。保存原因，便于修正号码、SIM 或网络。 |
| `partial` | 部分提交 | 已确认部分分片提交，其余明确失败或过期。显示逐片结果，保留已提交段。 |
| `unknown` | 结果待核实 | 任何一片可能已发出，但回包丢失、超时或提交窗口内掉电。优先显示该状态，即使其他片已有结果也暂停整单，避免自动重复收费。 |

状态变更与发送分片同时落盘。若“即将提交”已写入但发生掉电，恢复后统一按该片结果不明处理；这是把重复发送概率降下来的取舍。收到明确的 `+CMS ERROR` 时保留错误码；可能属于网络超时的错误仍按结果不明处理。

任务绑定本机用独立密钥对 SIM 稳定标识计算的 HMAC，网页只显示短指纹。换卡或暂时无法识别时冻结旧卡任务；重插原卡后仅继续仍有效且未进入不确定窗口的分片。SIM 提示需要 PIN 时显示现场处理原因，避免反复尝试。默认搜网等待 10 分钟，运行时用单调时钟，重启后用可信 UTC 恢复截止时间；无法判断是否过期就冻结，超期且从未提交的任务记 `expired`。人工放弃或另建任务均留存原 ID 和已知分片状态。

网页“再次发送”是带新幂等键的**新任务**。对 `partial` 和 `unknown` 显示已知段数及重复风险，由操作者明确选择。运营商状态报告可保存原始关联信息；只有报告能可靠匹配本次收件号码、发送窗口和模组引用时才显示送达。首版验收以模组提交记录和测试手机实际收到内容分别取证。

## 6. 数据模型、容量和恢复

### 6.1 本地数据对象

| 对象 | 关键字段 | 设计用途 |
| --- | --- | --- |
| 设备配置 | `schema_version`、板型、Wi-Fi 当前/候选配置、主机名、时区、配额、证书引用 | NVS 保存低频小配置；Wi-Fi 密码须供设备重连使用，由网络凭据存储维护，管理接口仅返回已配置标志。 |
| 身份与权限 | 管理员加盐校验值、调用方 `client_id`、Key 标识和摘要、范围、撤销状态 | 管理员和机器凭据分别管理。轮换 API Key 时保留逻辑调用方 ID。 |
| 收件消息 | `id`、`seq`、SIM 标识、发件人、正文、编码和分片状态、接收时间、已读标志、内容版本及云端确认状态 | 本地序号用于分页；随机消息 ID 跨重试稳定。同步确认关联最新版本，离线读状态和删除有可恢复的待办。 |
| 发件任务 | `id`、`client_id`、幂等键、规范化请求摘要、目的号码、正文、段数、绑定 SIM、状态、期限、错误码 | 同时作为发件箱历史、工作队列和 API 查询依据。 |
| 发送/接收分片 | 消息 ID、序号/总数、PDU 或其摘要、阶段、模组引用、错误及待清理槽位 | 用于重组、断电恢复、判定已提交片和释放原短信槽位。 |
| 审计与统计 | 事件时间、请求 ID、调用方、操作、结果、脱敏号码、用量 | 有界滚动。正文、验证码、密钥、Cookie 与 Wi-Fi 密码均不进入诊断日志。 |

### 6.2 持久性规则

- **写入与恢复。** LittleFS 内顺序追加带版本、长度、序号、类型和 CRC 的记录。一个提交帧可以包含“新任务 + 幂等键 + 配额占用”，写完并同步成功后才返回受理。启动时重放完整帧，忽略未写完的尾帧。中段损坏时，进入可导出诊断的只读状态；挂载失败不自动格式化用户历史。
- **删除与幂等。** 管理员删除来信后本地立即隐藏，云端删除按第 6.5 节确认；自动回收缓存只释放本机空间。已结束发件可删除历史，在幂等有效期内保留最小任务回执和摘要。进行中的发件不接受删除。
- **压缩与掉电。** 单写者记录待压缩的起始序号，分批写出新一代有效记录。压缩期间新提交仍先同步到旧代，切换前短暂串行补齐起始点后的变更，检查空间、逐帧 CRC 与末序号，再同步新文件和带代次/CRC 的清单，最后释放旧代。双份清单留有一个完整可读版本。重启先选已提交的完整一代，截断或封存损坏尾帧再追加。给收信及已受理发件的收尾留出写入余量。
- **容量不足。** 收件、发件、分片分别记账，并检查整个文件系统的可写余量。存储预警及收件补录按第 6.4 节执行，已受理任务的收尾空间和有效期内的幂等记录始终预留。
- **索引和时间。** RAM 只保留有界的 ID/偏移、待办队列和最近一页摘要，详情按需读取。提交时间、运营商短信时间、设备接收时间分别保存，统一输出带时区的时间戳；无可信时间时 API 可返回 `null` 并保留持久化顺序。

### 6.3 首板资源预算

主控实测 **4 MB（4096 KiB）**。自有工程已写入两块 1664 KiB 应用槽、640 KiB 的 `smsfs` 和其余 128 KiB 系统空间。应用从 `0x010000` 与 `0x1B0000` 开始，`smsfs` 从 `0x350000` 开始，分区末端为 `0x400000`。本板原厂布局仍待备份核对。参考示例使用 NVS 保存最多 50 条收件与 10 条发件，这些条数属于对照数据。自有数据区按第 6.4 节的字节预算管理。[项目分区 CSV](./firmware/partitions/gateway_4m.csv) · [示例分区](https://github.com/MineSunshineone/sms_forwarding/blob/v1.1.4/partitions_ota_1m6.csv)

建议首板从 **20 条/页、16 个待发任务、每个新任务最多 3 个发送分片、同时最多 2 个入站 HTTPS 客户端、1 个出站云同步**开始。它们是压测起点。同时触发手机登录、业务 API 请求、Worker 重连和连续来信，采集内部 8 位堆的最低余量、最大连续可分配块、各任务最低栈余量、UART 溢出数及云积压。桌面构建能验证镜像容量，TLS 握手峰值必须上板测。若握手失败或挤占收件，先延后出站握手、减少同时连接，再复测。第 10 节按实际镜像决定扩展空间。[乐鑫堆测量接口](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/api-reference/system/mem_alloc.html)

**把 Flash 优先留给功能程序。** 固件只嵌入基础页、入口及固定资源清单，首板目标为这些静态字节合计 **不超过 24 KiB**。完整 `webui/dist/` 只发布到 CDN，构建时排除在固件和 LittleFS 镜像之外。发布时使用 `idf.py size`、`idf.py size-files` 和最终 `.bin` 实长核对链接映射、网页资源及应用大小，另测开启云同步 TLS 时的可用堆。采用参考双 OTA 布局时，**单槽程序余量 = 1,703,936 字节 − 可烧录应用镜像实际字节数**。移出静态资源直接增加现有应用槽内可用空间；改变槽位或短信分区大小则需要单独调整分区表。24 KiB 为静态资源目标，具体节省量以同配置构建的嵌入版和 CDN 版差值为准。[ESP-IDF 体积分析](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/api-guides/tools/idf-size.html)

首板优先保留双 OTA 槽及回滚路径。若实测功能镜像仍接近单槽上限，可另评估串口升级的单槽版。以参考分区边界为例，把两个应用槽合并可得到 **3328 KiB** 的单应用空间，代价是失去双槽 OTA 回滚，切换前须备份并验证分区迁移。产品发版按实际固件与短信数据预算选定布局。[乐鑫分区表](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/api-guides/partition-tables.html) · [乐鑫 OTA 说明](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/api-reference/system/ota.html)

**从供方程序切换到自有分区。** 备份整片和已识别的分区表；如需继承已有来信，先从原程序可用的读接口导出，并用条数和抽样正文核对。供方 `smsdata` 使用 NVS，新固件的 LittleFS 有独立的分区标签、子类型和格式版本。首次迁移用串口安装匹配的新分区表与应用，验证后再导入；挂载失败转维护模式。以后双槽 OTA 沿用已部署的分区表，涉及布局变化的版本单列迁移与备份恢复验收。

### 6.4 收件箱能留多少，满了怎么办

**首板把最近 150 条作为整理目标，收件有效记录先按 128 KiB 预算。** “150 条”是产品目标，实际能留多少取决于每条消息写入 Flash 后的大小。举例说，70 个常用汉字的 UTF-8 正文占 210 字节，落盘还要保存号码、时间、ID、状态、记录头和索引。计算长短信时，按重组后的实际成本计量；未完成分片单独占空间。

自有分区已为 `smsfs` 划出 **640 KiB**。下表是接入 LittleFS 后首板填盘测试的设计预算。文件系统实际开销和在线可留条数由 M3、M6 测量。

| 数据区用途 | 暂定预算 | 验证重点 |
| --- | ---: | --- |
| 收件箱有效记录、持久化索引及云同步标记 | 128 KiB | 按字节记账，上传复用已存正文，待确认标记与记录一起恢复。 |
| 发件、幂等回执与配额记录 | 96 KiB | 已受理任务要能记录终态，未到期的回执可查。 |
| 未完成分片、槽位回收记录和有界审计 | 32 KiB | 重组落盘后回收已无恢复用途的原片，限制同时待组装量。 |
| 压缩时新一代有效数据的副本 | 256 KiB | 前三项合计最多 256 KiB。新一代写完、校验并切换成功后，才回收旧代。 |
| 文件系统开销、临时写入及安全余量 | 128 KiB | 按实际可写空间提前压缩，保留断电恢复和状态收尾所需空间。 |

以 **128 KiB ÷ 每条完整记录的平均占用**估算，只计算收件箱的字节预算。以下三档用于说明容量对短信长度的敏感程度，尚未在本板填满实测。

| 假设平均占用 | 按字节可容纳 | 对 150 条目标的影响 |
| --- | ---: | --- |
| 512 字节/条 | 256 条 | 150 条约占 75 KiB，先达到条数整理目标，仍有空间处理突发来信。 |
| 1 KiB/条 | 128 条 | 150 条需要 150 KiB，会先触及 128 KiB 预算，实际约 128 条。 |
| 2 KiB/条 | 64 条 | 长短信较多时，约 64 条就会用完收件预算。 |

**本地保留规则。** 达到 150 条或用收件预算约 88%（112 KiB）时触发整理。优先回收 D1 已确认、状态变更已同步的已读完整来信。空间紧张时，可回收同样已获确认的未读短信的本地副本，D1 保留正文与未读状态，概览分别标明本机缓存和云端历史。未确认来信、未同步操作及正在组装的分片始终保留。

**接近写满时。** 新来信无法安全落盘时，保留模组存储中的原槽位，页面提示“存储已满，来信待补录”，清理后重新扫描。如果模组仅直接上报，或模组存储也已满，后续来信可能丢失。发件任务使用独立预算，只有无法可靠受理新发件时才返回 `507`。

**离线窗口。** 以每天 20 条、150 条可用缓存为例，空缓存约可吸收 7.5 天来信。实际窗口取决于剩余字节、积压和长短信占比。所有云端写入均经设备主动 HTTPS 连接，穿透主机可以关机。

### 6.5 Cloudflare D1 云端收件箱

**一期把 D1 作为收件历史库。** ESP32-C3 通过 Wi-Fi 主动向 Worker 发起 HTTPS 请求，Worker 使用 `DB` 绑定写入 D1。已入库的短信在开发板或现场电脑关机后仍可从云端查阅。4 MB Flash 负责离线暂存、近期阅读和发件任务，机器调用的发送 API 仍由开发板执行。[D1 绑定与参数化查询](https://developers.cloudflare.com/d1/worker-api/d1-database/)

| 入口 | 调用方 | 职责 |
| --- | --- | --- |
| `sms-ingest.example.com/device/v1/inbox` | 设备通过 HTTPS POST | 上传本设备的一封短信，含稳定的 `message_id`、内容版本、发件人、正文、时间来源、分片状态和已收/总片数。 |
| `sms-ingest.example.com/device/v1/inbox/state` | 同一设备通过 HTTPS POST | 提交已读或删除操作，并核对仍在本机缓存的消息状态。仅交换本设备的 ID、版本和状态。 |
| `sms-history.example.com` | 经 Cloudflare Access 认证的管理员 | 查询 D1，按游标翻页、阅读、标记或删除。历史页与静态文件分别使用受保护的业务域名和公开的资源域名。 |

**落盘与补传。** 来信首次落盘时生成随机 128 位消息 ID，将正文与待同步标记一起提交。后台每次上传一封，复用本地正文，避免再存一份上传载荷。Worker 从设备凭据确定 `device_id`，校验字段并计算规范化内容摘要。D1 以 `(device_id, message_id)` 唯一标识一封信。同一版本同内容重试返回同一回执，同一版本内容不同返回 `409`。长短信后续补齐时沿用 ID、提高版本。旧版本重放不能覆盖新内容。Worker 用 D1 参数化语句和事务批处理完成条件写入与结果核对，等提交成功才返回含 ID、内容版本和摘要的确认。板端将匹配本地最新内容的确认持久化后，才允许回收缓存。[D1 批处理事务](https://developers.cloudflare.com/d1/worker-api/d1-database/#batch)

**失败处理。** Wi-Fi 断开、超时、服务异常时保留待同步标记，联网后按退避策略补传。限流时遵守 `Retry-After`。凭据失效或版本冲突时显示具体原因，保留原文以供核对。页面展示待上传量、最老待传时间和最近确认时间。板端最多同时进行一次云端 TLS 上传，保证模组接收任务能持续从 UART 读取数据。

| D1 对象 | 关键字段及约束 |
| --- | --- |
| `inbox_messages` | `archive_seq` 为递增整数主键，`(device_id, message_id)` 唯一。记录 `content_version`、`content_hash`、`sender`、`body`、`received_at`、`time_source`、`assembly_state`、`parts_total`、`parts_received`、`read_state`、`state_version`、`deleted_at`。索引 `(device_id, archive_seq)`，按序号倒序分页，另外展示原接收时间。 |
| 状态与删除 | 初次入库为未读。设备重传内容时保留云端读状态。显式标记操作带已知状态版本，发生并发冲突时采用 D1 最新状态。管理员明确删除时在云端清除正文、号码和内容摘要，保留最小删除标记以拦截重传。离线删除先在本机隐藏并持久化删除待办，即使该 ID 尚未入库，Worker 也能写入删除标记。主动回收缓存只释放本机空间。 |

**身份与容量。** 首板现场配置一枚独立的设备同步令牌，Worker 校验令牌后绑定到指定设备。它只获准同步自己的来信和状态。D1 绑定归 Worker 管理，板端只保存设备级凭据。管理员查看或修改云端历史时，Worker 验证 Access JWT 的签名、签发方和受众，并检查允许访问的设备。短信正文、验证码与令牌排除在请求日志和公共缓存之外。D1 当前免费方案单库上限为 **500 MB**，付费方案为 **10 GB**。若每条连同索引平均占 2 KiB，10 万条约占 195 MiB，正式容量以数据库实际增长和读写配额为准。[D1 限额](https://developers.cloudflare.com/d1/platform/limits/) · [Access 令牌校验](https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/authorization-cookie/validating-json/)

### 6.6 云端并发、删除及回执的落地约定

一封来信有两条独立的版本线。**设备生成内容版本**，用于初收和长短信补片。**D1 生成状态版本**，用于已读、未读和显式删除。设备上传正文时不携带覆盖读状态的指令。云端仅保存来信历史，板卡关机时云端页面仍可读信，实时发信入口显示“需要设备在线”；一期的 Worker 不代收待发任务。

| 先后顺序或故障 | Worker 返回 | 设备的持久化动作 |
| --- | --- | --- |
| 新内容，或相同版本相同摘要的重传 | D1 提交后返回 `status=stored`、`message_id`、`content_version`、`content_hash` | 核对本机当前 ID、版本、摘要全部匹配后，在日志追加确认帧；掉电丢回执仍可按原内容重传。 |
| 本机已从 v1 补齐为 v2，此时才收到 v1 的成功回执 | v1 回执只代表先前请求 | 继续保留 v2 待传，不能据此回收 v2。若 D1 已是更新版本，返回 `status=stale` 及现有版本，设备核对本地最新内容；版本异常时保留记录供诊断。 |
| 相同 ID、相同版本但正文摘要不同 | `409 CONTENT_CONFLICT` | 暂停该 ID 的自动重传并保留原文；其他来信继续同步。 |
| 先在板上或云端删除，稍后收到旧正文/旧已读操作 | 删除使用可先于正文建立的最小标记。再次删除返回同一结果；后来的上传返回 `status=deleted` 和 `state_version` | 合并已认证的删除确认，隐藏本机记录、取消该 ID 的内容和读状态待办。清理时仍核对 SIM 槽位，云端列表始终过滤已删除项。 |
| 两端同时修改已读，或读状态先于首次正文 | 带 `base_state_version` 更新；目标状态已满足则幂等返回。版本过期且目标不同时返回当前状态和版本；首次正文尚未入库则回复待归档 | 显式删除优先；其他冲突以 D1 返回状态为准，丢弃过期本地意图。离线期间最后一次本地读状态可合并，在正文获确认后再发。 |

**内容写入的核心 SQL。** 迁移须建立上节的唯一约束；`read_state` 初值为 0，`state_version` 初值为 0，`deleted_at` 允许为空。删除标记允许内容列为空、`content_version` 为 0。Worker 绑定参数，写入语句和按设备及消息 ID 查当前版本、摘要、删除标记的查询放入同一个 `DB.batch()`，用返回行判定上表结果。这样旧版本重试、签收失败重传和先删除后上传都可落在同一个约束上。[D1 事务批处理](https://developers.cloudflare.com/d1/worker-api/d1-database/#batch)

```sql
INSERT INTO inbox_messages (
    device_id, message_id, content_version, content_hash, sender, body,
    received_at, time_source, assembly_state, parts_total, parts_received
) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11)
ON CONFLICT(device_id, message_id) DO UPDATE SET
    content_version = excluded.content_version,
    content_hash    = excluded.content_hash,
    sender          = excluded.sender,
    body            = excluded.body,
    received_at     = excluded.received_at,
    time_source     = excluded.time_source,
    assembly_state  = excluded.assembly_state,
    parts_total     = excluded.parts_total,
    parts_received  = excluded.parts_received
WHERE inbox_messages.deleted_at IS NULL
  AND excluded.content_version > inbox_messages.content_version;
```

摘要输入的顺序固定为上述 11 个绑定字段去掉 `content_hash` 后的 10 项。整数取无前导零的十进制，时间统一用 UTC 的 `YYYY-MM-DDTHH:MM:SSZ` 或空值。逐项对 UTF-8 原始字节加四字节大端长前缀，空值长前缀固定为 `0xffffffff` 且无正文，最后计算 SHA-256 小写十六进制。这样 C3 和 Worker 对中文、换行、空字符串及无时间的输入可以共用测试向量。删除使用独立条件写入，清空正文、来源和摘要等内容字段，保留设备、消息 ID、删除时间及状态版本；即使设备长期离线后上线，旧内容也不能复活。

跨端固定向量（正文中的 `\n` 表示一个换行，`null` 表示缺少可信时间）。两端应独立算出 `4e09bc39d39870ff3520e6d979ae0c551efdbf2507bf9b57d2e8ba235c396170`。

```json
["dev-test","00000000000000000000000000000001",1,"+12025550123","联调\nOK",null,"unknown","complete",1,1]
```


## 7. 中文 Web 管理系统

| 页面 | 用户操作 | 关键交互 |
| --- | --- | --- |
| 首次设置 / 登录 | 选择 Wi-Fi、初始化管理员、登录与退出 | 手机优先布局。能明确提示密码错误、设备未入网或当前只处于配网模式。 |
| 概览 | 查看模组、网络、未读和待发数、收件占用与云同步 | 显示本机已用/预算 KiB、待传条数、最老待传时间、最近一次云端确认。 |
| 收件箱 | “本机近期”可离线阅读、回复、标记和删除；“云端历史”打开受 Access 保护的历史页 | 区分待同步和已入云。关掉开发板后可查 D1，回复或发信需要设备在线。 |
| 写短信 | 输入单个收件人和正文、预览编码及分段、确认发送 | 回复时预填号码。在同一次提交与重试期间复用请求键；收到任务 ID 后转到发件详情。 |
| 定时短信 | 创建、编辑、启停一次性或每日/每周重复任务；查看待执行/已结束任务与执行记录 | 到点自动加入发件队列，复用号码、分段和限额校验；支持失败重试宽限和下次执行时间计算。 |
| 联系人与模板 | 维护常用号码、分组和短信模板；写短信和定时短信页面可直接选用 | 联系人按最近使用排序，模板和联系人保存到本机 LittleFS。 |
| 发件箱 | 看来源、目的号码、段数、排队/提交/异常、按任务查详情、按条删除已结束历史 | 显示模组错误及可执行的处理方式，区分“已受理”“已提交”“已送达”“送达失败”。 |
| 系统设置 | 修改 Wi-Fi、配额、前端 CDN、Cloudflare 同步与穿透地址；管理管理员密码和业务 Key | CDN 提供测试、保存和恢复默认；云同步与穿透参数在网页中保存并校验。基础版也能更正地址。 |
| 设备信息 | 查版本、剩余存储、队列深度、近期错误；手动刷新信号/注册状态 | 通过预定义只读查询获取结果并限制频率。远程页面对外暴露的是业务操作，原始 AT 调试留给现场维护。 |

移动端用列表与详情两层展示，桌面可左右分栏。页面可见时才轮询轻量状态，有变化再取当前页。首次加载只查询一页摘要。

### 7.1 完整网页使用可更换的 CDN

| 内容 | 放在哪里 | 加载与更新方式 |
| --- | --- | --- |
| 首次配网、登录、基础收发与恢复页 `/basic` | ESP32-C3 固件 | 现场热点只开放配网；已认领设备的局域网基础页使用本地 HTML 表单、系统字体和少量样式，提供近期短信、发送及结果、Wi-Fi 与 CDN 修复。无外网且浏览器无缓存仍可使用，沿用会话、CSRF 和发送幂等机制。 |
| 完整界面的入口 HTML | 板上管理页由 ESP 返回，云端历史页由 Worker 返回 | 入口指定当前 UI/API 版本和 JS/CSS 摘要；板上入口始终显示到 `/basic` 的普通链接。 |
| 完整管理界面的 JS、CSS、图标和图片 | 默认从 Cloudflare Pages 的自定义资源域名分发，也可部署到管理员指定的 HTTPS CDN | 手机或电脑浏览器直接下载。板子不转发、不下载和持久缓存这批文件。优先用系统字体，如需字体文件也随静态资源发布。 |
| 短信、状态、会话及发信 API | 板上管理界面请求板上同源 API，云端历史界面请求 Worker 同源 API | 浏览器用相对路径发业务请求。静态域名只承载公开文件，业务响应使用 `Cache-Control: no-store`。 |

**切换 CDN 无需重刷固件。** 在“系统设置 → 前端资源地址”填写 `asset_base_url`，例如默认 `https://sms-assets.example.com/4gwifi/`，也可换成 `https://cdn.example.net/apps/4gwifi/`。将同一份前端构建产物按同样的相对路径镜像到新 CDN，再执行“测试并保存”。浏览器从候选地址匿名读取当前版本的 CSS、JS，核验摘要，测试过程不执行候选脚本；校验通过后由管理员保存到 NVS。失败沿用上一次可用地址。基础页支持恢复默认。云端历史 Worker 使用独立的 `ASSET_BASE_URL` 部署配置，两端可以选择不同 CDN。

**版本、完整性与缓存。** 构建产物按 `<基础地址>/releases/<ui_version>/` 存放，文件名带内容哈希。一份发布清单同时生成固件和 Worker 的入口文件名、SHA-384 摘要及兼容 API 版本。首版完整 UI 用一个 JS 和一个 CSS 入口，按固定摘要加载。浏览器以 SRI（`integrity`）和 `crossorigin="anonymous"` 校验跨域 JS/CSS；CDN 对公开静态资源允许匿名 CORS，请求不携带业务凭据。候选基址仅管理员可配置，支持 HTTPS 主机和路径前缀，拒绝凭据、查询串和片段。版本化文件可使用 `public, max-age=31536000, immutable`，按正确 MIME 类型返回；入口 HTML 重新验证或禁用缓存。CDN 回源或优化应保持原始 JS/CSS 内容，避免二次改写导致摘要不符。[Cloudflare Pages 分发与缓存](https://developers.cloudflare.com/pages/configuration/serving-pages/) · [Pages 自定义响应头](https://developers.cloudflare.com/pages/configuration/headers/) · [跨域资源完整性](https://developer.mozilla.org/en-US/docs/Web/Security/Defenses/Subresource_Integrity)

**失效与回滚。** 每次部署 CDN 时保留所有仍受支持固件引用的版本目录，先上线新资源，再更新固件或 Worker 的入口清单。用全新浏览器模拟超时、404、文件摘要不符和旧版本回退。即使脚本完全未加载，板上入口的普通链接也能打开 `/basic`，可更正地址或继续收发。设备同步及云端历史各用自己的业务域名，切换 CDN 只影响静态文件。

**旧 CDN 全部失效时如何修复。** 管理员从板上 `/basic` 打开同源设置页。填入候选基址后，板端只暂存候选；测试页用固件内置的小脚本以 `credentials: omit` 读取当前清单中的文件，在浏览器校验固定 SHA-384。该页 CSP 只为本次候选源额外开放 `connect-src`，业务页仍只加载已保存的资源源。测试通过后由同一管理会话带 CSRF、一次性测试编号提交；在 NVS 原子切换当前/上一个基址。测试失败或中途断电时保留原值。基础页可直接恢复固件默认值；浏览器禁用 JS 时仍能恢复默认并完成基础收发。入口发现 UI 所需 API 版本不兼容时显示基础页链接。

## 8. REST API 契约与调用示例

### 8.1 路由和权限

统一前缀 `/api/v1`，请求和响应使用 UTF-8 JSON。管理员网页使用 HTTPS 会话和 CSRF 令牌；业务系统使用 `Authorization: Bearer <设备API密钥>`。API Key 的默认授权为 `sms:send` 和 `sms:status:own`，仅能提交和查询本调用方任务。收件箱包含私人短信，一期仅对管理员开放。

| 方法与路径 | 调用方 | 行为 |
| --- | --- | --- |
| `POST /session`、`DELETE /session` | 浏览器 | 登录建立会话、退出销毁会话。密码修改后撤销旧会话。 |
| `GET /status` | 管理员 | 返回 Wi-Fi、模组、SIM、短信就绪、队列、容量、云同步及当前 UI 版本。 |
| `GET /inbox`、`GET /inbox/{id}` | 管理员 | 分页摘要与单条全文。支持 `cursor`、`limit`、`unread`、`from`。 |
| `PATCH /inbox/{id}`、`DELETE /inbox/{id}` | 管理员 | 以 `{"read":true}` 更新已读状态；按条删除。 |
| `POST /sms/preview` | 管理员 | 返回编码、段数、允许发送状态，和实际发送共用编码器。 |
| **`POST /outbox`** | 管理员或 `sms:send` | 创建一个待发送任务。`Idempotency-Key` 必填；一次只收一个号码。 |
| **`GET /outbox/{id}`** | 管理员或 `sms:status:own` | 查询任务状态、各段提交数、送达状态和错误；机器权限只返回自己任务的必要字段。 |
| `GET /outbox`、`DELETE /outbox/{id}` | 管理员 | 分页及状态筛选；删除已结束历史。在途任务返回冲突，结果不明的任务先核实或明确确认再清理。 |
| `GET /settings/wifi`、`POST /settings/wifi/test` | 管理员 | 查看脱敏配置，提交候选网络并异步试连。成功切换或失败回退后从状态页查看结果。 |
| `GET /admin/keys`、`POST /admin/keys`、`DELETE /admin/keys/{id}` | 管理员 | 列出 Key 元数据、签发、撤销。为同一调用方签发新 Key 可完成轮换。 |
| `POST /admin/assets/test`、`PATCH /admin/settings` | 管理员 | 前者产生限时测试编号和候选资源清单；后者提交已测试的 CDN 地址或恢复默认，也用于修改限额与时区。板上基础页走同一配置服务。 |
| `POST /admin/password` | 管理员 | 验证当前密码、更改密码并撤销旧会话。 |

列表默认 20 条，建议上限 50 条，可用 `offset` 指定页偏移，传入 `offset` 时额外返回 `total`；Web 管理页默认每页 10 条。返回 `items`、`next_cursor`；末页为 `null`。游标基于持久化序号，按从新到旧翻页，即使新短信同时到达也不会推动既有页的边界。每次查询对象同时核对归属；查询其他调用方的任务统一返回 `404`。

### 8.2 发送协议与幂等

- **输入。** JSON 只接收单个 `to` 和 `text`。号码按配置地区规范化，正文精确保留空格、换行和 Unicode 内容；用规范化号码及原文 UTF-8 的长前缀编码计算请求摘要。`Idempotency-Key` 取 1～64 个 `A–Z a–z 0–9 . _ : -` 字符。首版请求体上限建议 4 KiB，流式读取也执行相同限制。超限返回 `413`，有效编码但号码、字符或分段不合规则返回 `422`；缺键或 JSON 结构错误返回 `400`。
- **唯一性。** 以“逻辑调用方 ID + Idempotency-Key”去重，摘要覆盖规范化号码和完整正文。新请求返回 `202 Accepted`，附 `Location: /api/v1/outbox/{id}`。相同键及相同内容重放返回 `200` 和原 ID；同键不同内容返回 `409 IDEMPOTENCY_CONFLICT`。并发提交在同一写入边界执行查重与创建。
- **保留期。** 任务在途期间一直保留去重记录，终态后默认至少再保留 24 小时。设备时间不可信时保守延长；容量不足时停止接收新任务。保留期之外相同键可能成为新请求，调用方应持久化任务 ID 并优先查询。用户删除历史也不能提前释放有效幂等键。
- **限制。** 初始建议采用设备总量与调用方两层限额。首板示例为全设备每分钟最多新受理 5 个分片、滚动 24 小时 50 个分片，并允许在设置中调整。按段预占并随任务持久化；幂等重放不重复扣额。重启不清零用量，时间未校准时保守保留最近计数。这里限制的是受理段数，界面另列模组实际提交数。
- **临时故障。** 已确认可用的 SIM 暂时搜网，可受理并标为 `waiting_network`；无 SIM、型号不支持短信、绑定卡不明时拒绝新任务。有效的幂等重放先返回已有结果，不受当前 SIM 离线或队列已满影响。

例如调用方先把业务事件 `workorder-20261130-001` 写入自己的任务表，再向 `POST /api/v1/outbox` 发送以下 JSON。请求头为 `Content-Type: application/json`、设备 `Authorization: Bearer …` 和 `Idempotency-Key: workorder-20261130-001`。示例号码仅用于说明协议。

```json
{"to":"+12025550123","text":"网关联调 001，请回复收到。"}
```

成功受理后返回 `202`。`request_id` 用于单次 HTTP 请求的日志关联，`id` 用于持久查询；发件 ID 为 `out_` 加 32 位小写十六进制字符，与第 9 节隧道路由一致。

```json
{
  "id": "out_06203bd8af604831b059f5714fcd9312",
  "status": "queued",
  "parts_total": 1,
  "parts_submitted": 0,
  "delivery_status": "unconfirmed",
  "request_id": "req_7f28a1"
}
```

查询结果示例。UI 显示“1/1 段已提交，等待运营商回执”。

```json
{
  "id": "out_06203bd8af604831b059f5714fcd9312",
  "status": "submitted",
  "parts_total": 1,
  "parts_submitted": 1,
  "delivery_status": "unconfirmed",
  "error": null
}
```

| HTTP 状态 | 示例业务码 | 调用方处理 |
| --- | --- | --- |
| 400 / 413 / 422 | `INVALID_JSON`、`BODY_TOO_LARGE`、`SMS_TOO_LONG`（号码、字符另有字段错误） | 修正格式、号码、字符或长度后再提交。 |
| 401 / 403 | `AUTH_REQUIRED`、`SCOPE_DENIED` | 核对设备 Key、权限和隧道服务令牌；边缘拒绝的请求可能不会到达设备。 |
| 404 / 409 | `NOT_FOUND`、`IDEMPOTENCY_CONFLICT`、`TASK_IN_PROGRESS` | 校验 ID、原请求内容和当前状态。 |
| 429 | `RATE_LIMITED` | 遵守 `Retry-After`，以原幂等键重试。 |
| 503 / 507 | `SIM_NOT_READY`、`SMS_UNSUPPORTED`、`QUEUE_FULL`、`STORAGE_FULL` | 依据错误处理 SIM、等待队列或释放空间。结果已知无硬件短信能力时停止自动重试。 |

设备错误体统一为 `{"error":{"code":"SIM_NOT_READY","message":"SIM 卡尚未就绪"},"request_id":"req_7f28a2"}`。临时队列满使用 `503 QUEUE_FULL` 和 `Retry-After`；无法预留持久化空间使用 `507 STORAGE_FULL`。POST 后断线，以同一键、同一正文重试；拿回任务 ID 后优先查询，不能用新键反复试发。业务方对 `unknown`、`partial` 停止自动发送，查询返回 `parts_submitted`、`parts_unknown` 和分片序号。`waiting_network` 附 `hold_reason`，让值班人员区分搜网、换卡和无法复原期限。

### 8.3 在 Windows 上调用

以下是**计划实现的接口示例**。把测试手机号、设备 Key、Cloudflare 服务令牌放在调用方环境变量中。`SMS_EVENT_ID` 是业务系统预先分配并持久保存的唯一事件编号，同一业务事件重试时沿用。示例域名替换成部署时的实际域名。

```powershell
$base = 'https://sms-api.example.com'
$authHeaders = @{
    Authorization             = "Bearer $env:SMS_DEVICE_TOKEN"
    'CF-Access-Client-Id'     = $env:CF_ACCESS_CLIENT_ID
    'CF-Access-Client-Secret' = $env:CF_ACCESS_CLIENT_SECRET
}
$sendHeaders = $authHeaders.Clone()
$sendHeaders['Idempotency-Key'] = $env:SMS_EVENT_ID

$body = @{
    to   = $env:SMS_TEST_TO
    text = '短信网关联调：收到后请回复 OK。'
} | ConvertTo-Json -Compress

$sendParams = @{
    Method      = 'Post'
    Uri         = "$base/api/v1/outbox"
    Headers     = $sendHeaders
    ContentType = 'application/json; charset=utf-8'
    Body        = [System.Text.Encoding]::UTF8.GetBytes($body)
}
$job = Invoke-RestMethod @sendParams
Invoke-RestMethod -Method Get -Uri "$base/api/v1/outbox/$($job.id)" -Headers $authHeaders
```

局域网调用时把 `$base` 指向受信任的设备 HTTPS 主机名，只携带设备 Bearer Key 和发信所需的幂等键。生产业务可将“业务事件 ID、请求内容摘要、网关任务 ID、最近状态”存入自己的任务表；PHP/Python 的请求超时后按同一协议恢复。第一次查询可能仍在排队，可隔几秒重查，进入终态后停止轮询。


## 9. 内网穿透、认证与部署

### 9.1 现场部署方案

板上实时管理和远程发件沿用 **Cloudflare Tunnel + Access**。现场连接器可以部署在 NAS、软路由、小主机或 Windows 上，需要能够访问板卡 IP。关闭连接器会中断这两个板端公网入口。ESP 到 Worker 的收件同步、云端收件箱和 CDN 静态资源均独立运行。

| 入口 | 用途 | 认证 |
| --- | --- | --- |
| `https://sms-gw.home.arpa` | 局域网直连；由现场 DNS 解析到开发板保留 IP | 管理员会话或设备 API Key。部署工具为每台设备生成独立证书和私钥，由本地 CA 签发。SAN 覆盖内网主机名及现场使用的配网 HTTPS 地址；经可信本地调试通道配置板卡，客户端安装 CA 公钥证书。 |
| `https://sms-admin.example.com` | 远程访问完整中文管理界面 | Cloudflare Access 仅放行指定管理员身份，再校验设备会话。 |
| `https://sms-api.example.com` | 远程创建任务、查询本人任务 | Cloudflare Access 使用 `Service Auth` 策略校验服务令牌；开发板再校验设备 Bearer Key、作用域和任务归属。 |
| `https://sms-ingest.example.com` | 设备经 Wi-Fi 主动向 Worker 同步本机短信 | 独立设备同步凭据，仅授予本设备的写入及状态核对权限。 |
| `https://sms-history.example.com` | 云端收件历史，Worker 从 D1 读取 | Access 管理员登录，由 Worker 校验并限定设备范围。 |
| `https://sms-assets.example.com/4gwifi/` | 完整 Web 界面的公开静态文件，可切换为其他 HTTPS CDN | 只分发版本化公开资源，客户端校验 JS/CSS 摘要。 |

**部署顺序。**

1. 先在局域网完成网页登录、API 发信和状态查询。从常开主机验证设备证书、回源地址和端口；在路由器为板卡设置 DHCP 地址保留。
2. 为板端实时管理域名和业务发信域名分别建立 Access 应用。管理入口限制管理员，发信入口采用 Service Token。
3. 常开主机上的命名隧道只路由这两个板端域名。另将上报域和历史域绑定到 Worker，为历史域单独建立 Access 策略；资源域指向 Pages 或自选 CDN。
4. 动态页面及短信 API 使用 `Cache-Control: no-store`，仅对版本化的公开静态文件启用长期缓存。业务会话 Cookie 限定在业务主机。正文和密钥通过请求体或请求头传输，日志排除正文、验证码、凭据及含号码的查询参数。
5. 在手机上关掉 Wi-Fi，用蜂窝网络登录外网管理域名；再从外部业务机持服务令牌和设备 Key 发一条测试短信。按第 12 节验证无凭据、撤销凭据以及隧道中断三种情况。

下面是 Linux 常开主机的**路由片段示意**。命名隧道 ID、凭据文件和 DNS 记录在部署时配置。Windows 使用当地文件路径；例中的 `192.168.1.60` 替换为实机保留地址。管理域名服务网页与其配套 JSON 路由；API 域名只转发两种发件路径，设备继续限制 HTTP 方法和访问权限。

```yaml
originRequest:
  originServerName: sms-gw.home.arpa
  caPool: /etc/cloudflared/sms-origin-ca.pem
ingress:
  - hostname: sms-admin.example.com
    service: https://192.168.1.60:443
  - hostname: sms-api.example.com
    path: '^/api/v1/outbox(/out_[0-9a-f]{32})?$'
    service: https://192.168.1.60:443
  - service: http_status:404
```

用 `cloudflared tunnel ingress validate` 校验配置，并用 `cloudflared tunnel ingress rule` 分别测试发件详情、收件箱及未知域名的匹配结果。若隧道显示健康而页面打不开，依次查网关到板卡的 HTTPS、内网 IP、证书名称、CA 信任和 ESP 的 HTTP 请求头大小；带 Access 身份信息的请求头通常比单纯的局域网请求长，需在联调中实测取值。[Tunnel 工作方式](https://developers.cloudflare.com/tunnel/) · [路由规则](https://developers.cloudflare.com/tunnel/features/locally-managed-tunnels/configuration-file/) · [HTTPS 回源](https://developers.cloudflare.com/tunnel/troubleshooting/https-origins/) · [Access 管理员入口](https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/self-hosted-public-app/) · [Service Token 请求头](https://developers.cloudflare.com/cloudflare-one/access-controls/service-credentials/service-tokens/)

**现有网络的适配。** 如果现场路由器已有可认证的内网访问服务，可让它转发到板卡的 HTTPS 地址，沿用设备端会话、API Key 和验收用例。若仅有板卡与 Wi-Fi、现场没有常开连接器，可在 M5 改选“板端主动连中继”：板端通过 Wi-Fi 与自有服务器建立认证长连接，由服务器承载网页入口，仅转发已授权的短信业务请求，保留原任务 ID 和幂等规则。这一选择需要开发中继端及板端传输、验证可用堆空间，工时单独估算。

### 9.2 设备侧认证与运维

- 初始管理员凭现场取得的一次性初始化码认领；密码保存带随机盐和参数的慢哈希（如 PBKDF2-HMAC-SHA256，工作量以实板登录耗时标定）。会话使用高强度随机值，设置 `HttpOnly`、`Secure`、`SameSite` 和空闲超时。带 Cookie 的修改操作校验 CSRF 令牌及允许的来源，退出或改密立即撤销会话。
- API Key 使用足够长的随机 secret，按标识查找并恒定时间比较摘要。撤销后对新请求立即生效；轮换时允许短暂并行，再撤销旧 Key。管理会话和外部 Key 使用独立验证逻辑，隧道来源 IP、转发头和域名本身均不授予发信权。
- 设备端限制请求体、并发连接、登录尝试和短信分片额度。日志保留可诊断的错误类别与请求编号；浏览器按纯文本呈现短信。涉及短信内容和凭据的响应禁止共享缓存。管理员可查看最近调用方、操作时间与结果，用于对账。
- 发布包记录固件版本、配置与数据格式版本、板型、分区和构建哈希。现场保留管理密码恢复、证书过期前更新、隧道凭据轮换三项操作说明；私有 CA 的签名私钥和明文设备凭据均不进入源码。升级前保留可恢复的固件及必要数据备份；存储迁移先验证副本，失败维持可恢复状态。首版运营观察未读数、注册状态、队列最老等待时间、剩余空间、最近一次成功提交及模组错误。

认证实现参考 [OWASP REST 接口指南](https://cheatsheetseries.owasp.org/cheatsheets/REST_Security_Cheat_Sheet.html) 和[会话管理指南](https://cheatsheetseries.owasp.org/cheatsheets/Session_Management_Cheat_Sheet.html)。

### 9.3 云端与静态资源的发布顺序

1. 在 Cloudflare 分别创建测试、生产 D1，将对应数据库绑定到对应 Worker 的 `DB`，应用版本化迁移。为首板配置专用同步令牌；域名、凭据和数据库 ID 由部署环境提供。
2. 在测试环境用虚构短信验证重复上传、回执丢失重传、历史分页及权限，再启用生产设备。历史管理的所有路由均校验 Access 身份，其他 Worker 访问入口执行相同授权规则。
3. 构建 `webui/`，先将同一发布目录部署至 CDN，验证跨域响应头、MIME、内容摘要和旧版本可访问，再发布对应的 Worker 或固件。Pages 可在 `_headers` 中设置静态响应头。自选 CDN 实现同样的 URL 布局及响应行为。
4. 关闭现场穿透主机验证设备仍能上报；关闭开发板验证手机仍能查到云端历史；使用无缓存浏览器断开 CDN 验证 `/basic`。

## 10. 短信之后，这块 4 MB 板还能做什么

### 10.1 先算每个固件能长多大

**按供方参考布局，单次运行的程序可用 1,703,936 字节（1664 KiB）。** 供方 v1.1.4 发布清单中用于 OTA 的 `sms_forwarder_ota_v1.1.4.bin` 为 **1,278,656 字节**，装进同版单槽后余 **425,280 字节（415.31 KiB）**。同版 `full` 文件含其他烧录内容，计算单槽时取 `ota` 文件。这个数字可以作立项参照。本项目要同时提供 HTTPS 服务、D1 补传、基础页和可靠发件，目前尚无自有一期发布镜像，不能据此承诺还有 415 KiB。[v1.1.4 发布文件](https://github.com/MineSunshineone/sms_forwarding/releases/tag/v1.1.4) · [同版分区表](https://github.com/MineSunshineone/sms_forwarding/blob/v1.1.4/partitions_ota_1m6.csv)

把一期最终可升级应用镜像的实际大小记为 `S`，按同一单位 KiB 计算。**物理余量 = 1664 − S。** 建议首版先给依赖升级、证书与缺陷修复留 **128 KiB**；**可规划新功能 = max(0, 1664 − S − 128) KiB**。两次计算都只用一个槽，发布包启用签名时按含签名和填充的完整应用镜像计算。640 KiB 短信数据区单独核算。CDN 主要省下应用内原本嵌入的静态字节，D1 主要减轻本地历史数据的增长。

| 假设一期最终应用镜像 | 单槽物理余量 | 留 128 KiB 维护空间后 | 适合的选择 |
| --- | ---: | ---: | --- |
| 1280 KiB | 384 KiB | **256 KiB** | 可以依次试做在线监测、状态屏、环境采集，逐项编译和压测。 |
| 1440 KiB | 224 KiB | **96 KiB** | 优先上线在线监测，再按现场用途选 OLED 或传感器。 |
| 1536 KiB | 128 KiB | **0 KiB** | 优先做云端报表、导出和规则；新增板端驱动前重新核算。 |
| 1600 KiB | 64 KiB | **0 KiB** | 维护空间已有缺口，先用链接报告定位可裁减组件。 |

128 KiB 是本项目建议的维护额度，可在取得一期实测和升级记录后调整。若 `S > 1664 KiB` 则连当前镜像也无法按此布局发布，需先裁减或按第 6.3 节重新评估分区。两个 OTA 槽轮流承担当前版本与升级版本，预留双槽与实现远程 OTA 分属两个工作项。[乐鑫 OTA 分区及回滚](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/api-reference/system/ota.html)

**如果程序真的装不下，还可以保留双槽、缩小离线数据区。** 例如将 640 KiB 数据区改为 384 KiB，在其余系统区仍为 128 KiB 的前提下，两槽各由 1664 增至 **1792 KiB**，每个槽多 **128 KiB**。可先试算 64 KiB 来信、64 KiB 发件、16 KiB 分片及审计、144 KiB 压缩副本、96 KiB 文件系统与收尾，合计 384 KiB。平均每条占 1 KiB 时，本地来信预算约能留 64 条；原来最近 150 条的目标需重新评估。只有 M6 测得弱网积压、压缩和断电均能承受才选这套布局，D1 云端历史不受此调整影响。

**构建体积从源头控制。** 发布配置保留短信实际使用的 Wi-Fi、TLS、AT 与编解码组件，BLE、通用图形库和备选模组按功能开关编译。用 `idf.py size-components` 定位增量，用 `idf.py size-files` 找出重复资源和字库，最后以实际发布 `.bin` 验证单槽。对比报告同时保留已用 Flash、堆与栈数据，便于判断某个功能究竟受什么限制。[乐鑫 ESP-IDF 体积分析](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/api-guides/tools/idf-size.html)

### 10.2 后续实用功能与投入顺序

以下增量是**立项时给板端代码设的预算目标**，并非已测出的驱动大小。启用时用相同 IDF、板型、优化级别和签名设置，对比一期基线与“只打开该功能”的两个发布构建，再测同时启用的组合。外设、运行内存和短信存储各有独立约束。

| 顺序与功能 | 实际用途 | 板端 Flash 增量目标 | 依赖与验收条件 |
| --- | --- | ---: | --- |
| 1. 设备在线监测、离线告警 | 现场无人时能发现设备失联、蜂窝长期未注册或收件积压 | ≤16 KiB | 复用已有 Wi-Fi/TLS，同步轻量心跳，不传短信内容。建议每 5 分钟上报，云端连续错过 3 次才告警，恢复只通知一次。设备掉电由云端根据最后心跳判断失联，原因留待现场确认。 |
| 2A. OLED 本地状态屏 | 现场直接读 IP、时钟、SIM 注册、信号及待传条数 | ≤32 KiB | 优先 3.3 V I²C 的 SSD1306/SH1106；H3 的 GPIO0/1 候选作 SDA/SCL，须核接线、上拉和地址。128×64 单色整帧需 1024 字节 RAM，另计驱动和小字库。只订阅状态快照，局部刷新；屏故障仍能收发短信。 |
| 2B. 机房温湿度采集、越限告警 | 同一块板兼做设备间环境监测，曲线和告警在云端查看 | ≤48 KiB | 添加 3.3 V I²C 温湿度传感器，可与 OLED 共线，先核地址和总线上拉。建议每分钟采样、每 5 分钟批量上传，离线积压先用有界 RAM；缓冲满记录缺口。需要跨断电保留采样时另算数据预算。 |
| 3. 云端报表、导出和通知规则 | 跨日期检索、CSV 导出、每日摘要、选定事件触发 Webhook | **0 KiB**，限复用已有 D1 字段 | 在 Worker/D1 实现，稳定消息 ID 作为投递去重依据。可扩展多板面板；只有设备需额外采集或上报新字段时才增加固件。 |
| 4. Wi-Fi 中断后的 4G 告警备链 | 路由器断网时仍可把设备状态发到云端 | 先做单独构建测量 | 先确认实际 ML307A 后缀、SIM 数据套餐、APN 及模组发起 HTTPS 并校验服务器证书的能力。仅试少量上行状态包，蜂窝 AT 调度给收发短信优先；验证网络切换、堆峰值、流量和长时间收信。 |

**一期为这些功能只留接口。** 板上提供只读状态快照、稳定事件 ID、板型引脚表和版本化存储；云端按 `device_id` 隔离。OLED 与传感器默认不编译，完整页面、图表和字体放 CDN。云端报表可与一期后的第一个板端功能同时推进。预算紧时优先云端功能；需要现场读数选 OLED，需要远程监控环境选传感器。

**其他升级按依赖安排。** 通讯录和模板可先放管理端，沿用同一个发件 API；预约发送另设计持久任务、可信时钟、幂等和离线过期策略。机器读取来信时另授予 `sms:inbox:read`。无人值守设备远程升级另做签名、自检、回滚及数据兼容测试。若希望撤掉现场穿透主机，再单独设计设备主动取命令的受控中继。SPI 彩屏 ST7789 需额外核对时钟、数据、DC、CS、复位和背光引脚，可用空间与 H3 双线 OLED 分别验证；完整中文字体、通用彩屏图形库优先留到有资源数据后再选。

## 11. 分阶段开发计划

按一名熟悉嵌入式和 Web 的开发者估算，含 D1 同步、云端历史、可换 CDN 和内置基础版，合计约 **19～29 人日**。前提为已有可双向收发短信的 SIM、开发板、局域网及具备部署权限的 Cloudflare 账户。运营商排障和连续运行观察另留日历时间。

| 阶段 | 估算 | 实施工作 | 阶段验收 / 产物 |
| --- | --- | --- | --- |
| M0　板卡与短信能力 | 1～2 天 | 主控、容量已实测，板内接线已对表。依第 1.3 节记录原厂镜像、模组型号、AT 能力和手机双向收发 | 提交板型配置、镜像摘要、脱敏 AT 记录和含唯一编号的收发结果。 |
| M1　工程与 Wi-Fi | 2～3 天 | 建工程、板级配置、配网和回退、HTTPS、初始化管理员、状态页 | 重启三次能入网，错误 Wi-Fi 凭据能回退；无 SIM 时可登录并看原因。 |
| M2　模组与 PDU | 3～5 天 | 串口独占、应答/上报解析、编码、分片重组、注册状态 | 用主控与手机收发中英文；在等待命令回包时插入来信上报，双方均可正确解析。 |
| M3　持久化与 API | 3～4 天 | 数据模型、读写恢复、发件队列、幂等、权限、容量限制 | API 发信可按 ID 追踪；相同请求并发重试只有一个任务；断电不自动重发不确定分片。 |
| M3a　D1 与云端历史 | 3～5 天 | Worker、D1 迁移、设备上传和本地待办、管理员历史页、状态确认 | 首次上传、重复请求、离线恢复、删除重放测试通过；开发板断电仍可查看已同步记录。 |
| M4　中文 Web 与 CDN | 4～5 天 | 完整管理 UI、CDN 发布与热切换、基础页、设置及手机布局 | 完整界面与基础版均可收发；同一固件切换 CDN，冷缓存断网后仍能操作。 |
| M5　远程访问 | 1～2 天 | 准备现场连接器、实时管理与发件两个隧道域名、Access 策略，串联验证云端历史和静态资源路由 | 手机蜂窝网能查看云端历史、访问板上管理和授权发件。关闭连接器只影响板上的公网入口。 |
| M6　断电与交付 | 2～3 天 | 故障注入、压力与 24 小时观察、容量测算、清理日志、固件发布和恢复演练 | 交付固定版本固件与依赖、API 文档、现场部署及恢复说明和测试结果。 |

**落地顺序。** M0 用现有入口或最小诊断固件取得真机回包；等待测试 SIM 时，可在电脑上先实现 PDU 向量、模拟 UART、D1 迁移和幂等测试。M2/M3 先打通“单封中文来信落盘 → 单个 API 请求受理 → 手机收到 → 按 ID 查回执”，再加长短信、云同步与管理 UI。M4 从一部无缓存手机分别验证 CDN 完整页与局域网基础页。M6 冻结一期体积和压力记录，第 10 节的可选功能才有可比较的基线。

| 节点 | 应保存的可复查产物 |
| --- | --- |
| M0～M2 | 板型与模组能力表、脱敏 AT 交互和实机耗时、两种来信通知方式的支持情况、中文与边界 PDU 向量。注明所用 SIM 和运营商的实际能力。 |
| M3～M3a | 版本化日志格式、掉电恢复用例、API 请求/错误样例、D1 迁移、C3/Worker 的公共摘要向量，以及丢回执和删后重放的测试记录。 |
| M4～M6 | 对应同一版本的固件、自有分区表、构建配置及依赖锁、UI 资源清单、Worker 版本、恢复操作说明、发布应用镜像字节数、堆水位与真机收发记录。 |

## 12. 交付验收用例

| 编号 | 操作 | 可判定的通过条件 |
| --- | --- | --- |
| T01 配网回退 | 首次配置正确网络，再改为错误密码，最后断电重启 | 获得 IP，试连失败回到旧网；管理员和历史短信仍在。 |
| T02 网页收发 | 手机发“中文联调 A”，在收件详情回复“收到 A” | 发件人、正文和未读数正确；手机真实收到回复，发件箱记录来源为网页。 |
| T03 编码边界 | 测 70/71 个普通汉字、GSM 扩展符边界、超出首版编码范围的字符、空正文 | 段数与实际 PDU 一致，手机拼接顺序正确；不支持的输入有明确错误。 |
| T04 收件恢复 | 用样本注入乱序片、重复片、缺片；在读取槽位后、Flash 提交后、槽位清理前分别断电 | 存储型来信可补扫，同一条不重复入箱，槽位复用不误删，缺片有提示。直接上报型按实测限制记录。 |
| T05 API 幂等 | 同一调用方以同键同体并发 10 次，丢弃第一次 HTTP 响应后重试；再改正文复用同键 | 只创建一个任务、扣一次额度、发一次。返回同一 ID；改正文返回 409。 |
| T06 发送不确定性 | 模拟 `>` 前超时、`0x1A` 后丢回包、部分分片已提交后重启 | 能证明未提交的分片可恢复；可能已提交的记为 `unknown`，确认部分成功而其余被拒时记为 `partial`。 |
| T07 权限与撤销 | A、B 两个 Key 交叉查询；用发送 Key 读收件箱、改配置、撤销后再发 | 只能操作授权内容；撤销后设备拒绝新请求，日志中可关联请求 ID。 |
| T08 并发与资源 | 两个 HTTPS 客户端、连续来信、重复刷新列表，同时模拟队列和存储接近上限 | Web 可响应，没有串口争用；达到阈值返回约定错误，已受理任务有空间记录最终状态。 |
| T09 管理操作 | 标记已读/未读、翻页时插入新信、单条删除、删除已结束任务后重放有效幂等键 | 分页无重叠，标记和删除跨重启生效；重放只返回原回执。 |
| T10 隧道端到端 | 关闭手机 Wi-Fi，使用管理员身份访问；外部服务使用双凭据发信查状态；分别撤除一道凭据 | 合法访问成功。未授权请求被对应层拒绝；API 域名的管理页、收件箱路径均不放行。 |
| T11 独立故障与换卡 | 分别停止隧道、断 Wi-Fi、失去蜂窝注册、拔换 SIM | 局域网、模组、远程入口的故障可区分；换卡不会把旧任务从新 SIM 发出。 |
| T12 稳定性与回滚 | 运行 24 小时，覆盖重连、压缩、状态查询、重启和现场恢复 | 记录最低堆、队列高水位、存储增长、失败与恢复次数；无异常重启、无持续内存下降，恢复演练后可继续收发。 |
| T13 收件箱容量 | 将长短短信混合填满收件预算，保持在途发件并穿插压缩与断电 | 记录实测可留条数。未经云端确认的内容和变更受保护，可回收副本在 D1 仍可读；已受理发件仍能收尾。 |
| T14 云端同步 | 断 Wi-Fi 后持续收信，重启，再恢复联网并丢弃一次已提交响应；重放旧版本和已删除来信 | D1 每个消息 ID 只有一行、读状态不回退、删除内容不复现。本地只在确认最新版本后回收；设备令牌不能读取整库或发信。 |
| T15 CDN 与 4 MB | 同一固件先用 Pages，再切换到有路径前缀的其他 CDN；在无缓存浏览器模拟 404、超时、被改写的 JS/CSS 及无外网 | 换源无需刷机；已认领局域网从 `/basic` 收发和修复地址，首次配网入口可用。CDN 只接静态请求。报告列出基础 UI 字节数和发布应用实长。 |
| T16 串口提交边界 | 模拟器在 `>` 前后插入 `+CMTI`；分别模拟提交前日志写入失败、仅收到 `+CMGS: 7`、补到迟来的 `OK` | 安全退出输入态后才处理下一条命令；来信最终补读。只见引用的分片保留证据并记 `unknown`，提交前写盘失败的场景没有发出 `0x1A`，结果不明的场景该段只发出一次。 |
| T17 部分来信与旧回执 | 注入第 3、1、1 片，超过 5 分钟，再补第 2 片；在 v2 入库前后分别回放 v1 回执 | 页面先显示缺第 2 片，后补齐且只保留同一 ID；重复片不增版本。旧回执不能清除 v2 待传，重启后仍可补传。 |
| T18 云端覆盖顺序 | 在临时数据库执行“先删后传”“v2 后传 v1”“同版不同正文”“先标已读再补内容”，再以两个管理员会话并发改读状态 | 删除记录不复现；旧正文不覆盖新内容，同版冲突返回 409，内容补传不改变读状态。状态冲突按第 6.6 节返回，可关联同一消息 ID。 |
| T19 配网与云故障隔离 | 在 AP+STA 试连期从热点访问管理路由；首次认领后重启；保持局域网与蜂窝连通，分别断 DNS、校时和 Worker | 热点只可配网且不能签发 Key 或发送；认领码不能复用。局域网基础页和蜂窝收件可用，旧任务到期不明时冻结；同步故障不会重开热点。 |
| T20 扩展基线 | 以同一发布配置测最终应用文件、组件与静态字节，双客户端访问时叠加云端重连、连续收信与日志压缩 | 交付实际槽大小、镜像字节数、物理余量、扣维护预留后可分配余量、最低堆、最小观测连续块与 UART 溢出次数；记录入站/出站并发的最终可用值。 |

**交付判定。** 模拟器负责重放乱序、延迟、并发和精确掉电点；真机负责 SIM/模组双向收发、配网、USB 恢复、蜂窝网访问、压缩断电和 24 小时运行。至少保留一条带唯一编号的验收链，能从调用方事件 ID 找到网关任务 ID、分片提交回执和手机实际收到的内容，能从手机回复找到本地消息 ID、D1 记录及关板后的云端查询结果。报告注明自有固件版本、实际分区、现场条件和仍未验证的能力。
