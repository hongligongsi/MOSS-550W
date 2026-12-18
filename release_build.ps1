# ============================================================================
# MOSS 550W 固件发布包一键构建脚本
#
# 用法（在任意 PowerShell 里运行即可，脚本自己会加载 ESP-IDF 环境）：
#   .\release_build.ps1
#   .\release_build.ps1 -SkipBuild          # 复用已有 build 产物，只打包
#   .\release_build.ps1 -Version v3.1       # 自定义版本号
#
# 流程：
#   1. 加载 IDF v6.1.1 环境（D:\Espressif\idf_shell.ps1）
#   2. 把 firmware_skeleton 权威源码同步到编译工程（避免改了骨架却编译旧代码）
#   3. 重新生成后台内嵌页 admin_page.cc（HTML 是源文件，.cc 是生成物）
#   4. idf.py build
#   5. 收集 5 个烧录产物 + SHA256 + manifest.json + 文档 + 烧录命令
#   6. 打 zip 到 releases/，并额外生成源码发布包
#
# 注意：换电脑时只需修改下面「路径配置」区的 4 个路径。
# ============================================================================

[CmdletBinding()]
param(
    [string]$Version = 'v3.0-moss',   # 发布版本号，进入包名
    [switch]$SkipBuild                # 跳过编译，直接打包现有产物
)

$ErrorActionPreference = 'Stop'

# ---------------- 路径配置（换机器时改这里） ----------------
$RepoRoot   = 'C:\Users\hongliwang\Desktop\moss'
$IdfShell   = 'D:\Espressif\idf_shell.ps1'
$IdfPython  = 'C:\Users\hongliwang\.espressif\python_env\idf6.1_py3.13_env\Scripts\python.exe'
$ProjectDir = Join-Path $RepoRoot 'xiaozhi-esp32'
$AuthSrc    = Join-Path $RepoRoot 'firmware_skeleton\main\boards\esp-550w'
$BuildDir   = Join-Path $ProjectDir 'build'
$ReleaseDir = Join-Path $RepoRoot 'releases'

# ---------------- 0. 前置检查 ----------------
foreach ($p in @($IdfShell, $IdfPython, $ProjectDir, $AuthSrc)) {
    if (-not (Test-Path $p)) { throw "路径不存在：$p（请修改脚本顶部路径配置）" }
}

# ---------------- 1. 加载 IDF 环境 ----------------
Write-Host '[1/6] 加载 ESP-IDF 环境…' -ForegroundColor Cyan
. $IdfShell | Out-Null
if (-not $env:IDF_PATH) { throw 'IDF_PATH 未设置，环境加载失败' }

# ---------------- 2. 同步权威源码 ----------------
# firmware_skeleton 是唯一权威副本；xiaozhi-esp32 只是编译工程。
# robocopy 退出码 0~7 都是正常（0=无变化，1=有复制），>=8 才是错误。
Write-Host '[2/6] 同步权威源码到编译工程…' -ForegroundColor Cyan
$BoardDst = Join-Path $ProjectDir 'main\boards\esp-550w'
& robocopy $AuthSrc $BoardDst /E /NFL /NDL /NJH /NJS /NP /NC /NS | Out-Null
if ($LASTEXITCODE -ge 8) { throw "源码同步失败，robocopy 退出码 $LASTEXITCODE" }

# ---------------- 3. 重新生成后台内嵌页 ----------------
Write-Host '[3/6] 重新生成后台内嵌页…' -ForegroundColor Cyan
Push-Location $BoardDst
& python 'tools\gen_admin_page.py'
if ($LASTEXITCODE -ne 0) { throw 'admin_page.cc 生成失败' }
Pop-Location

# ---------------- 4. 编译 ----------------
if ($SkipBuild) {
    Write-Host '[4/6] 跳过编译（-SkipBuild），复用现有产物' -ForegroundColor Yellow
} else {
    Write-Host '[4/6] 编译固件（idf.py build）…' -ForegroundColor Cyan
    Push-Location $ProjectDir
    & $IdfPython (Join-Path $env:IDF_PATH 'tools\idf.py') build
    if ($LASTEXITCODE -ne 0) { throw "编译失败，退出码 $LASTEXITCODE" }
    Pop-Location
}

# ---------------- 5. 收集产物并写 manifest ----------------
Write-Host '[5/6] 收集产物、计算 SHA256…' -ForegroundColor Cyan
$commit = (& git -C $RepoRoot rev-parse --short HEAD).Trim()
$pkgName = "MOSS-550W-$Version-$commit"
$pkgDir  = Join-Path $ReleaseDir $pkgName
New-Item -ItemType Directory -Path $pkgDir -Force | Out-Null

# 5 个文件缺一不可：generated_assets.bin 内含 MOSS 唤醒词模型，漏烧会回退成默认引擎
$artifacts = @(
    @{ Rel = 'bootloader\bootloader.bin';          Addr = '0x0';       Note = 'Bootloader' },
    @{ Rel = 'partition_table\partition-table.bin'; Addr = '0x8000';    Note = '分区表 16m_550w.csv' },
    @{ Rel = 'ota_data_initial.bin';               Addr = '0xd000';    Note = 'OTA 初始数据' },
    @{ Rel = 'xiaozhi.bin';                        Addr = '0x20000';   Note = '应用固件' },
    @{ Rel = 'generated_assets.bin';               Addr = '0xc00000';  Note = '语音模型 + MOSS 唤醒词（必须烧）' }
)

$manifest = @()
foreach ($a in $artifacts) {
    $src = Join-Path $BuildDir $a.Rel
    if (-not (Test-Path $src)) { throw "缺少构建产物：$src" }
    $name = Split-Path $src -Leaf
    Copy-Item -LiteralPath $src -Destination (Join-Path $pkgDir $name) -Force
    $manifest += [pscustomobject]@{
        file    = $name
        address = $a.Addr
        size    = (Get-Item -LiteralPath $src).Length
        sha256  = (Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash.ToLowerInvariant()
        note    = $a.Note
    }
}

# manifest 里同时记录版本与提交，方便日后追溯某个 zip 对应哪次代码
$meta = [ordered]@{
    name       = $pkgName
    version    = $Version
    commit     = $commit
    built_at   = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
    chip       = 'ESP32-S3'
    flash_mode = 'dio / 80MHz / 16MB'
    files      = @($manifest)
}
# PS 5.1 的 Out-File -Encoding utf8 会写 BOM，标准 JSON 解析器不接受，故用无 BOM 编码写入
$manifestJson = $meta | ConvertTo-Json -Depth 4
$utf8NoBom = New-Object System.Text.UTF8Encoding -ArgumentList $false
[System.IO.File]::WriteAllText((Join-Path $pkgDir 'manifest.json'), $manifestJson, $utf8NoBom)

# 附带文档：烧录步骤、API、发布说明
foreach ($doc in @('Flash-and-Verify-MOSS.md', 'REST-API.md', 'Release-Notes.md')) {
    $docPath = Join-Path $RepoRoot ('wiki\' + $doc)
    if (Test-Path $docPath) { Copy-Item -LiteralPath $docPath -Destination $pkgDir -Force }
}

# 直接可复制的 esptool 命令（图形工具按 manifest.json 的地址表填也行）
$flashCmd = 'python -m esptool --chip esp32s3 -b 460800 --before default-reset --after hard-reset ' +
            'write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m ' +
            '0x0 bootloader.bin 0x8000 partition-table.bin 0xd000 ota_data_initial.bin ' +
            '0x20000 xiaozhi.bin 0xc00000 generated_assets.bin'
$flashCmd | Out-File (Join-Path $pkgDir 'FLASH.txt') -Encoding utf8

# ---------------- 6. 打 zip + 源码包 ----------------
Write-Host '[6/6] 打包 zip…' -ForegroundColor Cyan
$zipPath = Join-Path $ReleaseDir ($pkgName + '.zip')
Compress-Archive -Path (Join-Path $pkgDir '*') -DestinationPath $zipPath -Force

# 源码发布包（不含 build / managed_components 等大目录）
$srcScript = Join-Path $RepoRoot 'package_source.py'
if (Test-Path $srcScript) {
    & python $srcScript -Version $Version -OutDir $ReleaseDir
}

Write-Host ''
Write-Host '===== 发布包已生成 =====' -ForegroundColor Green
Write-Host "固件包：$zipPath"
Write-Host "解包目录：$pkgDir"
Write-Host "源码包：$ReleaseDir"
Write-Host ''
Write-Host '烧录命令（在解包目录执行）：' -ForegroundColor Yellow
Write-Host $flashCmd
