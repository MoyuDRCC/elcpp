@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

where pwsh >nul 2>nul
if errorlevel 1 (
  echo 需要 PowerShell 7 ^(pwsh^)，请先安装。
  pause
  exit /b 1
)

pwsh -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
set "RC=%ERRORLEVEL%"

rem 双击（无参数）时停在菜单退出处，命令行带参数时不打扰
if "%~1"=="" pause
exit /b %RC%
