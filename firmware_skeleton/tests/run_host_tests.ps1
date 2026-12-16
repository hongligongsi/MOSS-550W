# ============================================================================
# tests/run_host_tests.ps1
# Host unit tests runner (Windows PowerShell 5 compatible, ASCII only).
# - Finds g++ (PATH or PlatformIO mingw toolchain), compiles tests/test_logic.cpp
# - Runs Python static checks: tools/validate_config_json.py, tests/test_mcp_bounds.py
# Usage: from firmware_skeleton directory:  .\tests\run_host_tests.ps1
# ============================================================================
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

$gppDir = $null
$gpp = (Get-Command g++ -ErrorAction SilentlyContinue)
if ($gpp) {
    $gppDir = Split-Path -Parent $gpp.Source
} else {
    $candidates = @(
        "$env:USERPROFILE\.platformio\packages\toolchain-gccmingw32\bin",
        "C:\msys64\mingw64\bin",
        "C:\Program Files\mingw64\bin"
    )
    foreach ($c in $candidates) {
        if (Test-Path "$c\g++.exe") { $gppDir = $c; break }
    }
}
if (-not $gppDir) { Write-Host "ERROR: g++ not found"; exit 1 }
# MinGW needs its own bin directory on PATH to locate cc1plus / DLLs
$env:PATH = "$gppDir;" + $env:PATH

$exe = Join-Path $env:TEMP "moss_test_logic.exe"
Write-Host "== Build host unit tests =="
& g++ -std=c++14 -Wall -Wextra -Werror -O2 `
    -I "$root\main\boards\esp-550w" `
    "$root\tests\test_logic.cpp" -o $exe
if ($LASTEXITCODE -ne 0) { Write-Host "ERROR: compile failed"; exit $LASTEXITCODE }

Write-Host "== Run host unit tests =="
& $exe
if ($LASTEXITCODE -ne 0) { Write-Host "ERROR: tests failed"; exit $LASTEXITCODE }

Write-Host "== Build & run closed-loop PID simulation =="
$exe2 = Join-Path $env:TEMP "moss_test_gimbal_pid.exe"
& g++ -std=c++14 -Wall -Wextra -Werror -O2 `
    -I "$root\tests\stubs" `
    -I "$root\main\boards\esp-550w" `
    "$root\tests\test_gimbal_pid.cpp" `
    "$root\main\boards\esp-550w\gimbal_pid.cc" -o $exe2
if ($LASTEXITCODE -ne 0) { Write-Host "ERROR: gimbal pid test compile failed"; exit $LASTEXITCODE }
& $exe2
if ($LASTEXITCODE -ne 0) { Write-Host "ERROR: gimbal pid tests failed"; exit $LASTEXITCODE }

Write-Host "== Python static checks =="
python "$root\tools\validate_config_json.py"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
python "$root\tests\test_mcp_bounds.py"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
python "$root\tests\test_mcp_integration.py"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
python -m py_compile "$root\..\ota_helper.py" "$root\..\board_verify.py"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "== ALL HOST CHECKS PASSED =="
