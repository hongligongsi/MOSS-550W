@echo off
chcp 65001 >nul
title MOSS 550W Web Flasher
cd /d "%~dp0"

echo ============================================
echo   MOSS 550W · 网页烧录器
echo ============================================
echo.
echo 正在启动本地服务 http://localhost:8765/
echo 请使用 Chrome 或 Edge 打开；不要直接双击 index.html。
echo 烧录过程中请勿关闭此窗口。
echo.

where python >nul 2>nul
if %errorlevel% neq 0 (
    echo [错误] 未找到 Python。请先安装 Python 3 并加入 PATH。
    pause
    exit /b 1
)

rem 同步 releases/ 里的最新固件到 firmware/，让「载入固件」无需外网
python prepare_firmware.py

rem 延迟约 2 秒再打开浏览器，给本地服务留出启动时间
start "" /min cmd /c "ping -n 2 127.0.0.1 >nul & start "" http://localhost:8765/"

python -m http.server 8765 --bind 127.0.0.1
pause
