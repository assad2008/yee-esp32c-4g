#Requires -Version 5.1
<#
.SYNOPSIS
提交并推送 YeeESP32C4G 当前改动，等待 GitHub Actions 构建，下载升级包并烧录。

.DESCRIPTION
仅用于 assad2008/yee-esp32c-4g。默认使用保留配置的应用升级包。
首次安装请显式传入 -Package first-install，并在运行前确认用户已备份 Flash。

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File .opencode/skills/yee-firmware-release/scripts/release-flash.ps1 -Message "✨ feat(web): 首页显示 CPU 温度" -Port COM8

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File .opencode/skills/yee-firmware-release/scripts/release-flash.ps1 -Message "🐛 fix: 修正串口升级校验" -SkipFlash
#>
[CmdletBinding()]
param(
    [string]$Message,
    [string]$Port,
    [ValidateSet("upgrade", "first-install")]
    [string]$Package = "upgrade",
    [switch]$SkipTests,
    [switch]$SkipFlash,
    [int]$BuildTimeoutMinutes = 30
)

$ErrorActionPreference = "Stop"
try {
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    [Console]::OutputEncoding = $utf8
    $OutputEncoding = $utf8
} catch {
}
$expectedRepo = "assad2008/yee-esp32c-4g"
$workflow = "firmware.yml"

function Write-Step([string]$Text) {
    Write-Host ""
    Write-Host "==> $Text" -ForegroundColor Cyan
}

function Require-Command([string]$Name) {
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "缺少命令 '$Name'。请先安装并确保它在 PATH 中。"
    }
}

function Invoke-Native {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$ArgumentList = @()
    )
    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) {
        throw "$FilePath $($ArgumentList -join ' ') 失败，退出码 $LASTEXITCODE。"
    }
}

function Invoke-NativeWithRetry {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$ArgumentList = @(),
        [int]$Attempts = 3,
        [int]$DelaySeconds = 5
    )
    for ($attempt = 1; $attempt -le $Attempts; $attempt++) {
        & $FilePath @ArgumentList
        if ($LASTEXITCODE -eq 0) {
            return
        }
        if ($attempt -eq $Attempts) {
            throw "$FilePath $($ArgumentList -join ' ') 失败，退出码 $LASTEXITCODE。"
        }
        Write-Warning "命令失败，$DelaySeconds 秒后重试（$attempt/$Attempts）：$FilePath $($ArgumentList -join ' ')"
        Start-Sleep -Seconds $DelaySeconds
    }
}

function Get-GitOutput {
    param([string[]]$ArgumentList = @())
    $output = & git @ArgumentList
    if ($LASTEXITCODE -ne 0) {
        throw "git $($ArgumentList -join ' ') 失败，退出码 $LASTEXITCODE。"
    }
    return $output
}

function Get-WorkflowRuns([string]$Sha) {
    $json = $null
    for ($attempt = 1; $attempt -le 3; $attempt++) {
        $json = & gh run list --workflow $workflow --commit $Sha --limit 20 `
            --json databaseId,event,status,conclusion,url,createdAt
        if ($LASTEXITCODE -eq 0) {
            break
        }
        if ($attempt -eq 3) {
            throw "读取 GitHub Actions 运行记录失败。"
        }
        Start-Sleep -Seconds 5
    }
    if (-not $json) {
        return @()
    }
    return @($json | ConvertFrom-Json)
}

function Wait-WorkflowRun {
    param(
        [string]$Sha,
        [string[]]$Events,
        [int]$TimeoutSeconds
    )
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    do {
        $runs = @(Get-WorkflowRuns $Sha)
        $candidate = $runs |
            Where-Object { $Events -contains $_.event } |
            Sort-Object databaseId -Descending |
            Select-Object -First 1
        if ($candidate) {
            return $candidate
        }
        Start-Sleep -Seconds 5
    } while ((Get-Date) -lt $deadline)
    return $null
}

function Assert-PackageSums([string]$Directory) {
    $sumFile = Join-Path $Directory "SHA256SUMS"
    if (-not (Test-Path -LiteralPath $sumFile)) {
        throw "产物缺少 SHA256SUMS：$Directory"
    }
    foreach ($line in Get-Content -LiteralPath $sumFile) {
        if (-not $line.Trim()) {
            continue
        }
        $parts = $line.Trim() -split "\s+", 2
        if ($parts.Count -ne 2) {
            throw "无法解析 SHA256SUMS 行：$line"
        }
        $expected = $parts[0].ToLowerInvariant()
        $name = $parts[1].TrimStart("*")
        $path = Join-Path $Directory $name
        if (-not (Test-Path -LiteralPath $path)) {
            throw "产物缺少文件：$name"
        }
        $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
        if ($actual -ne $expected) {
            throw "SHA-256 校验失败：$name"
        }
    }
}

function Resolve-DevicePort {
    param([string]$Requested)
    if ($Requested) {
        if ($Requested -notmatch "^COM\d+$") {
            throw "串口格式应为 COMx，例如 COM8。收到：$Requested"
        }
        return $Requested.ToUpperInvariant()
    }

    $probe = "import json; from serial.tools import list_ports; print(json.dumps([{'device': p.device, 'vid': p.vid, 'pid': p.pid, 'description': p.description, 'hwid': p.hwid} for p in list_ports.comports()]))"
    $raw = & python -c $probe
    if ($LASTEXITCODE -ne 0) {
        throw "无法读取串口列表。请先运行：python -m pip install pyserial"
    }
    $ports = @()
    if ($raw) {
        $ports = @($raw | ConvertFrom-Json)
    }
    $esp = @($ports | Where-Object { $_.vid -eq 0x303A -and $_.pid -eq 0x1001 })
    if ($esp.Count -eq 1) {
        return $esp[0].device.ToUpperInvariant()
    }

    $listing = ($ports | ForEach-Object { "  $($_.device)  $($_.description)" }) -join "`n"
    if (-not $listing) {
        $listing = "  （没有发现串口）"
    }
    if ($esp.Count -gt 1) {
        throw "发现多个 ESP32 USB Serial/JTAG 串口，请用 -Port 指定：`n$listing"
    }
    throw "没有发现 ESP32 USB Serial/JTAG 串口（VID 303A / PID 1001）。`n可用串口：`n$listing`n请检查数据线，或显式传入 -Port COMx。"
}

function Ensure-Esptool {
    $version = & python -c "import esptool; print(getattr(esptool, '__version__', ''))" 2>$null
    $ok = $false
    if ($LASTEXITCODE -eq 0 -and $version -match "^(\d+)\.(\d+)") {
        $major = [int]$Matches[1]
        $minor = [int]$Matches[2]
        $ok = ($major -eq 5 -and $minor -ge 7)
    }
    if (-not $ok) {
        Write-Host "安装 esptool 5.7.x ..."
        Invoke-Native python @("-m", "pip", "install", "--disable-pip-version-check", "esptool>=5.7,<6")
    }
}

# ---------- 前置检查 ----------
Write-Step "检查仓库和工具"

Require-Command git
Require-Command gh
Require-Command python
if (-not $SkipTests) {
    Require-Command node
}

$root = Get-GitOutput @("rev-parse", "--show-toplevel")
$root = $root.Trim()
Set-Location $root

$remote = Get-GitOutput @("remote", "get-url", "origin")
$remote = $remote.Trim()
if ($remote -notmatch "github\.com[:/]assad2008/yee-esp32c-4g(\.git)?$") {
    throw "origin 不是本项目（$expectedRepo）：$remote"
}

& gh auth status 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0) {
    throw "GitHub CLI 未登录。请先运行 gh auth login。"
}

$branch = Get-GitOutput @("rev-parse", "--abbrev-ref", "HEAD")
$branch = $branch.Trim()
if (-not $branch -or $branch -eq "HEAD") {
    throw "当前处于 detached HEAD。请先切换到一个分支。"
}

Write-Host "仓库：$expectedRepo"
Write-Host "分支：$branch"
Write-Host "模式：$Package"

# ---------- 提交前检查与测试 ----------
Write-Step "检查工作区"
& git status --short
if ($LASTEXITCODE -ne 0) {
    throw "读取 git status 失败。"
}
$status = & git status --porcelain
if ($status) {
    if (-not $Message) {
        throw "工作区有未提交改动。请用 -Message 提供提交说明后重试。"
    }
} else {
    Write-Host "工作区干净，跳过提交。"
}

if (-not $SkipTests) {
    Write-Step "运行主机测试"
    $jsTests = @(Get-ChildItem -Path (Join-Path $root "tests/host") -Filter "*.test.mjs" |
        ForEach-Object { $_.FullName })
    if ($jsTests.Count -gt 0) {
        & node --test @jsTests
        if ($LASTEXITCODE -ne 0) {
            throw "主机 JS 测试失败，未提交、未推送。"
        }
    }
    Invoke-Native python @("-B", (Join-Path $root "tests/host/upgrade_test.py"))
}

# ---------- 提交并推送 ----------
Write-Step "提交并推送"
if ($status) {
    Invoke-Native git @("add", "-A")

    $staged = @(& git diff --cached --name-only)
    if ($LASTEXITCODE -ne 0) {
        throw "读取暂存文件失败。"
    }
    $sensitive = @($staged | Where-Object {
        $_ -match "(^|/)(\.env|\.dev\.vars|id_rsa|id_ed25519)$" -or
        $_ -match "(^|/)sdkconfig(\.old)?$" -or
        $_ -match "\.(pem|key|p12|pfx|jks)$"
    })
    if ($sensitive.Count -gt 0) {
        throw "暂存区包含疑似敏感文件，已停止提交：`n$($sensitive -join "`n")`n请移除后重试。"
    }

    $messageFile = [System.IO.Path]::GetTempFileName()
    try {
        $utf8 = New-Object System.Text.UTF8Encoding($false)
        [System.IO.File]::WriteAllText($messageFile, $Message, $utf8)
        Invoke-Native git @("commit", "-F", $messageFile)
    } finally {
        Remove-Item -LiteralPath $messageFile -Force -ErrorAction SilentlyContinue
    }
}

Invoke-Native git @("push", "origin", $branch)
$sha = (Get-GitOutput @("rev-parse", "HEAD")).Trim()
Write-Host "提交：$sha"

# ---------- 等待或触发 Actions ----------
Write-Step "查找 GitHub Actions 构建"
$run = Wait-WorkflowRun -Sha $sha -Events @("push") -TimeoutSeconds 30
if (-not $run) {
    Write-Host "push 没有触发构建，手动启动 workflow_dispatch ..."
    Invoke-NativeWithRetry gh @("workflow", "run", $workflow, "--ref", $branch)
    $run = Wait-WorkflowRun -Sha $sha -Events @("workflow_dispatch") -TimeoutSeconds 60
}
if (-not $run) {
    throw "GitHub Actions 运行记录没有出现。请检查 $workflow 是否存在于分支 $branch。"
}
Write-Host "运行地址：$($run.url)"

Write-Step "等待构建完成"
$deadline = (Get-Date).AddMinutes($BuildTimeoutMinutes)
$info = $null
while ($true) {
    $raw = & gh run view $run.databaseId --json status,conclusion,url
    if ($LASTEXITCODE -ne 0) {
        throw "读取 Actions 运行状态失败：$($run.url)"
    }
    $info = $raw | ConvertFrom-Json
    if ($info.status -eq "completed") {
        break
    }
    if ((Get-Date) -ge $deadline) {
        throw "等待构建超时（$BuildTimeoutMinutes 分钟）：$($run.url)"
    }
    Start-Sleep -Seconds 15
}
if ($info.conclusion -ne "success") {
    Write-Warning "构建失败，以下为失败日志："
    & gh run view $run.databaseId --log-failed
    throw "GitHub Actions 构建失败（$($info.conclusion)）：$($run.url)"
}
Write-Host "构建成功。"

# ---------- 下载并校验产物 ----------
Write-Step "下载固件产物"
$artifact = if ($Package -eq "first-install") {
    "4gwifi-esp32c3-first-install"
} else {
    "4gwifi-esp32c3-upgrade"
}
$downloadDir = Join-Path $root ("firmware/build/ci/" + $run.databaseId)
if (Test-Path -LiteralPath $downloadDir) {
    Remove-Item -LiteralPath $downloadDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $downloadDir | Out-Null
Invoke-NativeWithRetry gh @("run", "download", $run.databaseId, "-n", $artifact, "-D", $downloadDir)

if ($Package -eq "first-install") {
    $image = Get-ChildItem -Path $downloadDir -Recurse -Filter "merged-binary.bin" |
        Select-Object -First 1
    if (-not $image) {
        throw "产物中没有找到 merged-binary.bin：$downloadDir"
    }
    $packageDir = $image.DirectoryName
} else {
    $tool = Get-ChildItem -Path $downloadDir -Recurse -Filter "upgrade.py" |
        Select-Object -First 1
    if (-not $tool) {
        throw "产物中没有找到 upgrade.py：$downloadDir"
    }
    $packageDir = $tool.DirectoryName
}

Assert-PackageSums $packageDir
if ($Package -eq "upgrade") {
    Invoke-Native python @("-B", (Join-Path $packageDir "upgrade.py"), "--package", $packageDir, "--check")
}
Write-Host "产物目录：$packageDir"

if ($SkipFlash) {
    Write-Step "已跳过烧录"
    Write-Host "提交：$sha"
    Write-Host "运行：$($run.url)"
    Write-Host "产物：$packageDir"
    exit 0
}

# ---------- 烧录 ----------
Write-Step "准备烧录"
Ensure-Esptool
$devicePort = Resolve-DevicePort $Port
Write-Host "串口：$devicePort"

if ($Package -eq "first-install") {
    Write-Warning "首次安装会覆盖配置区。请确认已按 docs/provisioning.md 备份原厂 Flash。"
    $imagePath = Join-Path $packageDir "merged-binary.bin"
    Invoke-Native python @("-m", "esptool", "--chip", "esp32c3", "--port", $devicePort, "write-flash", "0x0", $imagePath)
} else {
    Invoke-Native python @("-B", (Join-Path $packageDir "upgrade.py"), "--package", $packageDir, "--port", $devicePort)
}

Write-Step "完成"
Write-Host "提交：$sha"
Write-Host "运行：$($run.url)"
Write-Host "产物：$packageDir"
Write-Host "串口：$devicePort"
Write-Host "固件已烧录。请重新打开设备网页核对版本和各项配置。"
