@echo off
chcp 65001 >nul
title 注册通知身份（让灵动岛能读 Windows 通知中心）
echo ============================================
echo  注册通知身份
echo ============================================
echo.
echo 这一步把本软件注册为 Windows 通知监听者，
echo 之后所有软件发到通知中心的通知都能进灵动岛，
echo 带应用头像、标题和正文。
echo.
echo 前提：Windows 设置 - 隐私和安全性 - 开发人员选项
echo       已打开「开发人员模式」。没开的话脚本会报错，
echo       开好之后重新双击本文件即可。
echo.
echo 正在注册，请稍等...
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Register-NotificationIdentity.ps1" -DevelopmentRegistration -InstallDirectory "%~dp0.."
if errorlevel 1 (
  echo.
  echo 注册失败。常见原因：
  echo  1. 开发人员模式没开；
  echo  2. 软件正在运行，请先退出软件再重试；
  echo  3. 解压目录被移动过，请在新位置重新运行本文件。
  echo.
  pause
  exit /b 1
)
echo.
echo 注册成功！还差最后一步授权：
echo 即将打开 Windows 设置的「通知访问」页面，
echo 请把本软件（HaloDesk）的开关打开。
echo 然后重新启动软件，灵动岛就能收到所有软件的通知了。
echo.
start ms-settings:privacy-notifications
pause
