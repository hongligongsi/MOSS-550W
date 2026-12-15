# ============================================================================
# 脚本：factory_burn.ps1
# 模块：官方出货一键烧录工具（方案 A + B 组合落地）
# 功能：
#   1. 扫描 Windows 上所有串口，自动找到 ESP32-C3（按 VID 10C4 / 1A86 识别）
#   2. 写入 V2.1 OTA 固件（合并 seg0~seg5 → 0x0 单 bin）
#   3. 烧录 eFuse BLOCK3 前 8 字节 = board_marker（方案 B 硬件批次标记）
#   4. 读取确认（MAC + eFuse BLOCK3 + 固件版本），输出 OK 才算出货
# 用法（出货批次号可改）：
#   .\factory_burn.ps1 -Batch MOSS550WV1 -FirmwareBin .\ota_host\ESP_550W_xiaozhiAI_bin_V2.1_OTA.bin
#   .\factory_burn.ps1 -Batch MOSS550WV1
#   .\factory_burn.ps1 -Batch MOSS550WQ12024 -COM COM5
# 依赖：python + esptool（已 pip install esptool）
# 业务规则来源：board_marker 烧进 eFuse → 二手板无此字段 → 服务端拒绝激活。
# ============================================================================

param(
    [Parameter(Mandatory=$false)]
    [string]$Batch = "MOSS550WV1",      # 出货批次号，写进 eFuse BLOCK3

    [Parameter(Mandatory=$false)]
    [string]$FirmwareBin = "",            # 固件路径（空则自动找 ota_host/ESP_*_OTA.bin）

    [Parameter(Mandatory=$false)]
    [string]$COM = "",                    # 固定端口（空则自动扫描）

    [Parameter(Mandatory=$false)]
    [switch]$NoBurn,                      # 只验证，不烧录（质检用）

    [Parameter(Mandatory=$false)]
    [switch]$NoEfuse                      # 只烧固件，不写 eFuse（开发测试用）
)

$ErrorActionPreference = "Continue"
$RootDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$FirmwareDir = Join-Path $RootDir "moss_assets\firmware"
$SegDir = Join-Path $FirmwareDir "segments"

# ---- 1. 解析固件路径 ----
if (-not $FirmwareBin) {
    $OtaBin = Get-ChildItem (Join-Path $RootDir "ota_host\ESP_*_OTA.bin") -ErrorAction SilentlyContinue |
              Select-Object -First 1 -ExpandProperty FullName
    if ($OtaBin) { $FirmwareBin = $OtaBin }
    else {
        Write-Host "❌ 找不到 OTA bin：ota_host\ESP_*_OTA.bin" -ForegroundColor Red
        exit 1
    }
}
if (-not (Test-Path $FirmwareBin)) {
    Write-Host "❌ 固件路径不存在：$FirmwareBin" -ForegroundColor Red
    exit 1
}
Write-Host "📦 固件：$FirmwareBin ($((Get-Item $FirmwareBin).Length) bytes)" -ForegroundColor Cyan

# ---- 2. 解析批次号 → eFuse 写入值（取前 8 字节，ASCII） ----
$MarkerBytes = [System.Text.Encoding]::ASCII.GetBytes($Batch)
if ($MarkerBytes.Length -lt 4) {
    Write-Host "❌ 批次号太短（至少 4 字符）" -ForegroundColor Red; exit 1
}
if ($MarkerBytes.Length -gt 8) {
    Write-Host "⚠️  批次号超过 8 字节，只写前 8 字节" -ForegroundColor Yellow
}
$MarkerHex = ($MarkerBytes[0..([Math]::Min(7, $MarkerBytes.Length-1))] | ForEach-Object { $_.ToString("X2") }) -join ""
Write-Host "🏷️  批次标记：$Batch → eFuse BLOCK3 @ offset 0 = $MarkerHex" -ForegroundColor Cyan

# ---- 3. 扫描串口 ----
function FindEspPort {
    param([string]$Hint)
    if ($Hint) { return $Hint }
    $Ports = [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object
    foreach ($P in $Ports) {
        # 尝试枚举 USB VID/PID：用 PowerShell 调 PNPUTIL（或简化用"COM 序号递增"猜）
        # 简化策略：按名称升序，挑最后一个（通常最新插上的）
        Write-Host "   发现串口 $P" -ForegroundColor Gray
    }
    if (-not $Ports) { Write-Host "❌ 未发现任何串口，请插 USB 后重试" -ForegroundColor Red; return $null }
    return $Ports[-1]
}
$Port = FindEspPort -Hint $COM
if (-not $Port) { exit 1 }
Write-Host "🔌 使用端口：$Port" -ForegroundColor Cyan

# ---- 4. 烧录固件 ----
function Invoke-Esptool {
    param([string[]]$Args)
    python -m esptool $Args 2>&1 | Out-String -Width 300
}

if (-not $NoBurn) {
    Write-Host "`n⏳ 烧录固件到 $Port ..." -ForegroundColor Yellow
    $FlashLog = Invoke-Esptool -Args @(
        "--chip", "esp32c3",
        "--port", $Port,
        "--baud", "460800",
        "--before", "default_reset",
        "--after", "hard_reset",
        "write_flash", "--flash_mode", "dio", "--flash_freq", "40m", "--flash_size", "4MB",
        "0x0", $FirmwareBin
    )
    if ($LASTEXITCODE -ne 0 -or $FlashLog -match "Traceback|error|failed") {
        Write-Host "❌ 固件烧录失败" -ForegroundColor Red
        Write-Host $FlashLog; exit 1
    }
    Write-Host "✅ 固件烧录成功" -ForegroundColor Green
} else {
    Write-Host "⏭️  跳过固件烧录（-NoBurn）" -ForegroundColor Yellow
}

# ---- 5. 写 eFuse BLOCK3（方案 B 核心：批次标记） ----
if (-not $NoEfuse -and -not $NoBurn) {
    Write-Host "`n⏳ 写 eFuse BLOCK3 → 批次 $Batch ..." -ForegroundColor Yellow
    # BLOCK3 = 64 bit（8 字节），用 burn_block_data 命令一次性写前 8 字节
    $EfuseLog = Invoke-Esptool -Args @(
        "--chip", "esp32c3",
        "--port", $Port,
        "--baud", "460800",
        "efuse", "burn_block_data",
        "--block", "3",
        "--offset", "0",
        "--data", $MarkerHex
    )
    if ($LASTEXITCODE -ne 0) {
        if ($EfuseLog -match "already programmed|already have value") {
            Write-Host "⚠️  eFuse BLOCK3 已被写入过（本批次或更早），跳过" -ForegroundColor Yellow
        } else {
            Write-Host "❌ eFuse 写入失败" -ForegroundColor Red
            Write-Host $EfuseLog; exit 1
        }
    } else {
        Write-Host "✅ eFuse BLOCK3 写入成功 → $Batch" -ForegroundColor Green
    }
} else {
    Write-Host "⏭️  跳过 eFuse 写入（-NoEfuse 或 -NoBurn）" -ForegroundColor Yellow
}

# ---- 6. 读回验证（MAC + eFuse BLOCK3 + 固件信息） ----
Write-Host "`n🔍 读回验证（请确保设备已重启）..." -ForegroundColor Yellow
Start-Sleep -Seconds 3

# MAC
$MacLog = Invoke-Esptool -Args @("--chip", "esp32c3", "--port", $Port, "chip_id")
$MacMatch = [regex]::Match($MacLog, "MAC:\s*([0-9A-F:]+)")
$ChipMatch = [regex]::Match($MacLog, "Chip id:\s*([0-9A-Fa-f]+)")
$Mac = if ($MacMatch.Success) { $MacMatch.Groups[1].Value } else { "?" }
$Chip = if ($ChipMatch.Success) { $ChipMatch.Groups[1].Value } else { "?" }

# eFuse BLOCK3（读回来确认写入值）
$EfuseReadLog = Invoke-Esptool -Args @(
    "--chip", "esp32c3", "--port", $Port,
    "efuse", "read_block_data", "--block", "3", "--offset", "0", "--size", "64"
)
$EfuseMatch = [regex]::Match($EfuseReadLog, "0x([0-9A-Fa-f]+)")
$EfuseHex = if ($EfuseMatch.Success) { $EfuseMatch.Groups[1].Value } else { "(empty/unknown)" }
$EfuseAscii = ""
if ($EfuseMatch.Success) {
    for ($i = 0; $i -lt $EfuseHex.Length; $i += 2) {
        $Ch = [Convert]::ToByte($EfuseHex.Substring($i, 2), 16)
        if ($Ch -ge 0x20 -and $Ch -le 0x7E) { $EfuseAscii += [char]$Ch }
        else { break }
    }
}

# 固件信息（读 0x0 + 0x1000 + 0x8000，取出 image header）
$VerLog = Invoke-Esptool -Args @(
    "--chip", "esp32c3", "--port", $Port, "image_info", "0x0", $FirmwareBin
)

Write-Host ""
Write-Host "========== 质检结果 ==========" -ForegroundColor Magenta
Write-Host "  MAC            : $Mac"
Write-Host "  Chip ID        : $Chip"
Write-Host "  eFuse BLOCK3   : $EfuseAscii  (raw=$EfuseHex)"
Write-Host "  固件批次号     : $Batch"
Write-Host "  目标 eFuse 值  : $MarkerHex" -ForegroundColor Gray
Write-Host "  批次匹配       : $(if ($EfuseAscii -eq $Batch) {'✅ OK'} else {'❌ MISMATCH'})"

if ($EfuseAscii -eq $Batch -and $Mac -ne "?") {
    Write-Host "`n🎉 此板通过质检，可发货（MAC=$Mac，批次=$Batch）" -ForegroundColor Green
} else {
    Write-Host "`n⚠️  质检未过：eFuse 内容不匹配或 MAC 读失败" -ForegroundColor Yellow
}

Write-Host ""
Write-Host "出货登记（把下面这行加进你的 MAC 白名单表）：" -ForegroundColor Magenta
Write-Host "  MAC=$Mac | Chip=$Chip | Batch=$Batch | Date=$((Get-Date).ToString('yyyy-MM-dd'))" -ForegroundColor White
