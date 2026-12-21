@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

if not exist "build\uav_gcs_web.exe" (
    echo [C Core Web] Chua thay build\uav_gcs_web.exe, dang bien dich bang mingw32-make...
    mingw32-make web
    if errorlevel 1 (
        echo [LOI] Bien dich that bai! Kiem tra lai gcc / mingw32-make trong PATH.
        pause
        exit /b 1
    )
)

echo [GCS Web C] Dang mo trinh duyet http://127.0.0.1:8088 ...
start "" /b cmd /c "timeout /t 1 /nobreak >nul && start http://127.0.0.1:8088"
build\uav_gcs_web.exe --port 8088
if errorlevel 1 (
    echo.
    echo [LOI] Ung dung thoat voi ma loi %errorlevel%.
    pause
    exit /b %errorlevel%
)
