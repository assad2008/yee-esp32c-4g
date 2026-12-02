---
name: YeeESP32C4G 固件发布与烧录
description: 仅用于 YeeESP32C4G（assad2008/yee-esp32c-4g）：提交并推送当前改动，触发或等待 GitHub Actions 构建 ESP32-C3 固件，下载升级包并烧录到串口设备。
---

# YeeESP32C4G 固件发布与烧录

调用方式：`@yee-firmware-release`，或直接要求“提交代码、构建固件并烧录到设备”。

## 适用范围

只在本仓库 `assad2008/yee-esp32c-4g` 使用。脚本会校验 `origin`，不要改到其他仓库运行。

固定信息：

- 工作流：`.github/workflows/firmware.yml`，名称 `Build ESP32-C3 firmware`
- 升级包产物：`4gwifi-esp32c3-upgrade`（默认，保留 Wi-Fi、管理员密码、Key、SIM 绑定和短信数据）
- 升级工具允许设备已有 otadata，但当前启动槽必须是 `ota_0`；启动槽为 `ota_1`、CRC 无效或状态不是 VALID 时会拒绝
- 首次安装产物：`4gwifi-esp32c3-first-install`（会覆盖配置区，仅在用户明确确认时使用）
- 构建环境：GitHub Actions 中的 ESP-IDF 5.5.4，目标 `esp32c3`

## 执行前检查

1. 确认用户要的是完整流程：提交并推送代码 → 构建固件 → 下载固件 → 烧录设备。只做其中一步时不要直接套用完整脚本。
2. 查看 `git status --short`、`git diff --stat` 和必要的 `git diff`。确认改动属于同一件事，且不包含 `.env`、`.dev.vars`、证书、私钥、`sdkconfig`、构建产物或日志。
3. 如果改了 `webui/src/app.js` 或 `app.css`，先运行 `node webui/build.mjs --pin`，并把生成的 `ui_manifest.h`、`cloud/worker/ui-manifest.mjs` 一起提交。主机测试中的资源校验会检查这一点。
4. 确认串口。脚本会优先自动识别 Espressif USB Serial/JTAG（VID `303A`、PID `1001`）。找不到或有多个候选时，停下来让用户给出 `COMx`，不要猜。
5. 默认使用 `upgrade`。只有用户明确说明是全新板或要求首次安装时，才使用 `first-install`。首次安装前提醒用户按 `docs/provisioning.md` 备份原厂 Flash，并关闭串口监视器。

## 一条命令执行

在仓库根目录运行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .opencode/skills/yee-firmware-release/scripts/release-flash.ps1 `
  -Message "<提交说明>" `
  -Port COM8
```

Actions 构建通常需要几分钟。执行时把命令超时设为 30 分钟（例如 `1800000` 毫秒），或放到后台并等待脚本结束；不要在中途重复触发。

常用参数：

| 参数 | 说明 |
| --- | --- |
| `-Message` | 工作区有改动时必填。按仓库风格写，例如 `✨ feat(web): 首页显示 CPU 温度` |
| `-Port` | 串口名，例如 `COM8`。省略则自动识别唯一的 ESP32 USB Serial/JTAG |
| `-Package upgrade` | 默认值，烧录应用升级包，保留设备配置和短信数据 |
| `-Package first-install` | 全量首次安装，会覆盖配置区。必须得到用户明确同意 |
| `-SkipTests` | 跳过主机测试。仅当用户明确要求快速构建时使用 |
| `-SkipFlash` | 只提交、构建、下载和校验，不烧录 |
| `-BuildTimeoutMinutes` | 等待 Actions 的超时，默认 30 分钟 |

脚本会依次完成：

1. 校验仓库、`origin`、`gh` 登录状态和当前分支
2. 运行主机 JS 测试和 `tests/host/upgrade_test.py`（除非 `-SkipTests`）
3. 有改动时执行 `git add -A` 并提交
4. 推送到 `origin` 当前分支
5. 优先复用本次提交的 push 构建；没有触发时执行 `gh workflow run firmware.yml`
6. 等待工作流结束；失败时输出失败日志并停止。GitHub API 的临时网络错误会自动重试
7. 下载并校验产物到 `firmware/build/ci/<run-id>/`
8. 自动识别串口、确保 esptool 为 5.7.x，然后烧录
9. 输出提交 SHA、Actions 地址、产物目录和烧录结果

提交说明要描述实际改动，不要使用“update code”之类的空泛内容。参考现有历史：`✨ feat(web): ...`、`🐛 fix: ...`。

## 成功后

向用户报告：

- 提交 SHA 和工作流地址
- 下载目录
- 使用的串口和升级包类型
- 设备是否已重启

升级包不会清除配置。提示用户重新打开设备网页，确认固件版本、Wi-Fi、收发件、机器 Key 和云同步正常。使用 `first-install` 后需要重新配网，并重新设置管理员密码和云同步。

## 失败处理

| 现象 | 处理 |
| --- | --- |
| `gh` 未登录 | 让用户运行 `gh auth login`，不要索要 token |
| 主机测试失败 | 先修复问题。资源摘要失败时运行 `node webui/build.mjs --pin` 后重试 |
| `git push` 被拒绝 | 说明远端有新提交。让用户决定拉取或合并，禁止 `--force` |
| 工作流没有出现 | 脚本会自动 dispatch。仍失败时检查分支上是否存在 `firmware.yml`，以及 Actions 是否被禁用 |
| Actions 构建失败 | 用 `gh run view <run-id> --log-failed` 查看日志，修复后重新执行完整流程 |
| 没有 ESP32 串口 | 检查数据线、USB 口和驱动。列出可用串口让用户确认，不要随机烧录 |
| 串口被占用 | 关闭 `idf.py monitor`、Arduino 串口监视器或其他串口工具后重试 |
| `Device partition table differs` | 板端分区表与升级包不一致，停止烧录，先核对设备固件和分区布局 |
| `Device is configured to boot ota_1` | 设备当前从另一个 OTA 槽启动，工具只更新 `ota_0`。先核对启动槽，不要盲目擦除 |
| `OTA data partition ... invalid` / `not in VALID state` | otadata 异常或升级未完成。停止烧录，先核对启动槽和上次 OTA 状态 |
| 校验失败 | 不要烧录。重新下载同一 run 的产物；仍失败时重新构建 |

## 安全红线

- 不要在其他仓库运行本技能；脚本会拒绝非本项目 `origin`。
- 禁止 `git push --force`、改写历史或跳过 hooks。
- 禁止提交密钥、证书、`.env`、`sdkconfig` 和构建产物。
- 未经用户明确同意，禁止使用 `-Package first-install`。
- 端口不明确时禁止烧录。
- 测试、构建或产物校验任一失败时禁止烧录。
- 不要根据脚本的部分输出宣称成功，以脚本退出码和最终烧录输出为准。
