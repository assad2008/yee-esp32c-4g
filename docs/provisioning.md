# 设备配网与现场恢复

准备 ESP32-C3 / ML307A 开发板、可传数据的 USB 线、Windows 电脑和 2.4 GHz 个人 Wi-Fi。配网和网页登录可以先于插 SIM 完成。以下以 COM8 为例，在设备管理器中核对实际端口。运行 USB 工具时先关闭串口监视器。

## 1. 首次安装固件

已有本项目固件的设备要升级时，使用下方的应用升级包。全新安装会改写开发板分区。请在能访问实物的 ESP-IDF PowerShell 中先保存原厂整片镜像，并将备份留在本机。

```powershell
$backup = Join-Path $env:USERPROFILE ('4gwifi-factory-{0}.bin' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
if (Test-Path -LiteralPath $backup) { throw '备份文件已经存在' }
python -m esptool --port COM8 read-flash 0 0x400000 $backup
if ($LASTEXITCODE -ne 0 -or (Get-Item -LiteralPath $backup).Length -ne 4194304) { throw '备份未完成' }
Get-FileHash -Algorithm SHA256 -LiteralPath $backup
```

如需保留原厂来信，应在原程序内另行导出核对。按 README 构建固件后，在 `firmware` 目录运行 `idf.py -p COM8 flash`。每次烧写使用同一版本构建目录中的启动程序、分区表与应用。

短信数据分区位于 `0x350000`，长度 `0xA0000`。首次安装遇到“存储只读或不可用”时，先确认备份、分区地址和该区域的原有内容。仅在确认放弃该区域全部旧数据后，才可在现场用 `python -m esptool --port COM8 erase-region 0x350000 0xA0000` 清除该区域，然后重启设备。正常重配 Wi-Fi 和找回管理员均不需要这一步。

### 1.1 升级已配置的设备

下载并解压 Actions 的 `4gwifi-esp32c3-upgrade`，在包内运行 `python .\upgrade.py --port COM8`。运行需要 esptool 5.7 或更新的 5.x 版本。工具先校验应用和分区表文件的 SHA-256，再读取板端的分区表及 OTA 启动记录。当前 USB 升级包适用于项目默认分区及默认启动槽 `ota_0`。如果工具报告布局或启动槽不匹配，先核对板端固件版本和分区，保留原始数据。

升级完成后，用原管理员密码登录，并核对 Wi-Fi、收发件、机器 Key 和云同步配置。升级写入期间保持 USB 供电。若中途断开，重新连接并运行同一应用升级工具。

对于本机构建，在项目根目录执行以下命令，把同一次构建生成的应用和分区表整理成升级包。

```powershell
$package = Join-Path $PWD 'firmware/build/upgrade'
New-Item -ItemType Directory -Force -Path $package | Out-Null
Copy-Item -Path firmware/build/wifi4g_gateway.bin,firmware/build/partition_table/partition-table.bin -Destination $package
Get-ChildItem -LiteralPath $package -Filter '*.bin' | ForEach-Object {
    '{0}  {1}' -f (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash.ToLowerInvariant(), $_.Name
} | Set-Content -Encoding ascii -LiteralPath (Join-Path $package 'SHA256SUMS')
python tools/upgrade.py --package $package --port COM8
```

## 2. 可选：通过 USB 初始化 HTTPS 设备证书

手机热点配网可直接跳到第 3 节，USB 配网见第 4 节。两种方式都可以在全新烧录后使用。需要通过 HTTPS 管理时，再按本节安装设备证书。

在项目根目录执行。每台设备使用独立的新文件名。若路由器会为板卡保留固定地址，请如示例用 `--ip` 预先加入该 IP。mDNS 已关闭，局域网访问请使用设备 IP；HTTPS 访问时该 IP 必须在证书 SAN 中。

```powershell
python -m pip install -r tools/requirements.txt
python tools/provision.py --port COM8 info
python tools/provision.py --port COM8 tls --ca .\gateway-01-ca.cer --ip 192.168.1.60
```

工具读取本板主机名，生成一张设备证书，经 USB 写入并重启。证书覆盖本板主机名、热点 IP `192.168.4.1` 和显式传入的局域网 IP；主机名只用于证书标识和 Tunnel 回源校验，不再通过 mDNS 解析。运行 `tls` 会轮换证书，CA 文件已存在时会停止。以后常规配网只需运行 `setup` 或 `wifi`。

在将要管理设备的电脑和手机上安装该板的 CA **公钥证书**。Windows 可为当前用户运行以下命令。Android 在系统的“安装 CA 证书”入口选择该文件，iOS 安装描述文件后在“关于本机 → 证书信任设置”启用该根证书的完全信任。环境限制安装 CA 时，可先用第 4 节的 USB 方法配网，再从已信任该证书的管理电脑进入网页。

```powershell
certutil -user -addstore Root .\gateway-01-ca.cer
```

## 3. 手机热点配网

> 当前固件已关闭 WPA3 与 IPv6。路由器需提供 2.4 GHz WPA2/开放网络，管理页面使用 IPv4 地址访问。

1. 首次开机自动开放配网热点。运行 `python tools/provision.py --port COM8 setup` 可随时重新开启或延长热点，并查看 `SSID`、`PASS`、信道和地址。口令每次开机随机生成，同一次开机内重开热点可使用同一口令。离线时板卡单独在 2.4 GHz 信道 1 广播热点；仅在手动扫描或提交试连时使用客户端接口。
2. 手机上打开 Wi-Fi 设置，连接刚显示的 `4gwifi-xxxx`，输入本次随机口令。如果系统提示该热点没有互联网，选择保持连接。
3. 在浏览器手动打开 **http://192.168.4.1/setup**。可直接输入路由器的 SSID，也可点击“扫描附近网络”，稍后刷新结果。已安装证书的设备也支持 HTTPS。
4. 输入路由器 Wi-Fi 密码，点击“试连并保存”。开放网络可留空，受保护网络的口令为 8～63 字节。设备取得候选网络的 DHCP 地址后保存，成功后约 8 秒关闭热点。如果超时，设备在 60 秒后回退原网络。首次配网失败时可在热点剩余开放时间内重试。
5. 将手机切回目标 Wi-Fi，打开设备的 **http://设备IP/** 或 **https://设备IP/**（证书需包含该 IP）。使用固定账户 `admin` 登录。首次登录使用初始密码 `123654!`，已有自定义密码的设备继续使用原密码。登录后，可在“设置 → 管理员密码”修改为 10～128 字节的新密码。

热点每次开放 10 分钟，仅能操作配网。开机已有配置但 60 秒仍未取得 IP 时，设备也会开放一次恢复热点。窗口结束后继续尝试原网络。网页提交试连时，热点可能跟随目标路由器切换信道，手机可重连同名热点并刷新结果。普通运行期间路由器掉线时，设备退避重连。

## 4. 不切换手机热点，直接用 USB 配网

```powershell
python tools/provision.py --port COM8 wifi
```

按提示输入 Wi-Fi 名称和密码。密码输入时不回显，工具通过 USB 提交，等待设备给出 `connected` 和局域网 IP，或 `rolled_back`。USB 试连开始前会关闭板卡配网热点。首次配网失败且尚未保存过 Wi-Fi 时，板卡会重新开放配网热点。

将管理电脑或手机连接到设备所在网段，然后打开 `http://设备IP/`，例如 `http://192.168.10.58/`。使用 `admin` 和当前管理员密码登录。HTTP 会明文传输登录凭据和页面数据，请在受信任的局域网内使用。

## 5. 日常更换网络和恢复

| 情况 | 操作 |
| --- | --- |
| 可以登录原网络 | “系统设置 → Wi-Fi 网络”填写候选网络并试连。切换成功后让手机加入新网络，继续使用板卡 IP 访问。 |
| 找不到热点 | 现场 USB 重新执行 `setup`，以最新输出的口令为准。普通断网不会自行打开热点。 |
| IP 无法访问 | 确认手机与开发板在同一局域网、路由器允许客户端互访。在路由器 DHCP 租约或 USB 日志查 IP。HTTPS 访问时，该 IP 需要在设备证书 SAN 中。 |
| 地址正确但提示证书异常 | 核对是否为当前这台板的 CA、主机名、IP 及客户端时间。证书轮换后管理终端需要信任新 CA。 |
| CDN 无法访问 | 完整管理页可能无法加载；通过串口重新配网，或重新烧录/恢复固件内置前端资源。设备不再提供 `/basic` 轻量回退页。 |
| 忘记管理员密码 | 现场运行 `python tools/provision.py --port COM8 recover-admin`，按提示输入串口名确认。重启后使用初始密码 `123654!` 登录。短信和 Wi-Fi 配置保留，原管理会话失效。 |
| Wi-Fi 已连，短信仍不能发送 | 到“设备信息”查看 SIM、蜂窝注册、PDU 和存储状态。首次上板需用已开通短信的 SIM 做双向收发验证。 |
| 可现场收发，云端持续积压 | 查看云配置、设备校时、DNS 和上报域证书。恢复外网后设备自动补传。 |

USB 调试口是本机维护入口，可配置证书、进入配网或恢复管理员。部署时应控制设备及调试口的物理访问。
