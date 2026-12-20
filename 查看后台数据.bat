@echo off
chcp 65001 >nul
title MOSS 550W 后台数据探测
cd /d "%~dp0"

echo ============================================
echo   MOSS 550W · 后台数据探测
echo ============================================
echo.
echo 本工具会登录设备后台并读取状态、时间、MQTT、灯效等数据，
echo 生成报告 board_report.txt（只读，不修改设备任何设置）。
echo.

where python >nul 2>nul
if %errorlevel% neq 0 (
    echo [错误] 未找到 Python。请先安装 Python 3 并加入 PATH。
    pause
    exit /b 1
)

echo 正在探测，请稍候...
echo.
python board_probe.py %1
echo.
echo --------------------------------------------
if exist board_report.txt (
    echo 报告已生成：board_report.txt
    echo 正在打开报告...
    start "" notepad board_report.txt
) else (
    echo 未生成报告，请检查上方错误信息。
)
echo.
pause
