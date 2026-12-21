@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

echo [GCS Python Core] Dang khoi dong main.py...
python main.py
if errorlevel 1 (
    echo.
    echo [LOI] Ung dung thoat voi ma loi %errorlevel%.
    pause
    exit /b %errorlevel%
)
