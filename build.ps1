# elcpp 统一构建入口：不带参数运行弹菜单，也可以直接指定预设。
#
#   .\build.ps1                                   # 菜单（build.bat 双击同效）
#   .\build.ps1 -Preset win-x64-release           # 单个目标
#   .\build.ps1 -Preset cross-linux-arm64-release,cross-linux-arm64-sdk
#   .\build.ps1 -Preset win-x64-release -Fresh    # 先清空该目标的构建目录
#
# 中间产物在 build\<平台-架构>\<配置>\，交付物在 dist\<平台-架构>\{demo,sdk}\。
param(
  [string[]]$Preset = @(),
  [string[]]$Cache = @(),   # 附加缓存变量，形如 KEY=VALUE（export-sdk 用来透传版本号）
  [string]$InstallPrefix = "",  # 可选：覆盖 SDK 默认安装目录（供 export-sdk.ps1 直接合包）
  [switch]$Fresh,
  [switch]$NoMenu
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

# ---- 工具定位：支持环境变量覆盖、vswhere 自动发现与标准安装目录回退 ----
function Find-VisualStudio {
  foreach ($envPath in @($env:EL_VS_ROOT, $env:VSINSTALLDIR)) {
    if ($envPath -and (Test-Path (Join-Path $envPath "Common7\Tools\VsDevCmd.bat"))) {
      return $envPath.TrimEnd('\', '/')
    }
  }
  $vswhere = $null
  $vswhereCmd = Get-Command vswhere -ErrorAction SilentlyContinue
  if ($vswhereCmd) {
    $vswhere = $vswhereCmd.Source
  } elseif (${env:ProgramFiles(x86)}) {
    $candidate = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $candidate) { $vswhere = $candidate }
  }
  if ($vswhere) {
    # 优先选带 C++ 工具链的 VS 2022，其次任意最新可用版本
    $v17 = & $vswhere -version "[17.0,18.0)" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
    if ($v17 -and (Test-Path (Join-Path $v17 "Common7\Tools\VsDevCmd.bat"))) { return $v17 }
    $latest = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
    if ($latest -and (Test-Path (Join-Path $latest "Common7\Tools\VsDevCmd.bat"))) { return $latest }
    $any = & $vswhere -latest -products * -property installationPath 2>$null | Select-Object -First 1
    if ($any -and (Test-Path (Join-Path $any "Common7\Tools\VsDevCmd.bat"))) { return $any }
  }
  $pfBases = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ } | Select-Object -Unique
  $searchGlobs = $pfBases | ForEach-Object { Join-Path $_ "Microsoft Visual Studio\*\*" }
  return Get-ChildItem $searchGlobs -Directory -ErrorAction SilentlyContinue |
    Where-Object { Test-Path (Join-Path $_.FullName "Common7\Tools\VsDevCmd.bat") } |
    Sort-Object {
      $ver = Split-Path $_.Parent.FullName -Leaf
      if ($ver -match '^\d+$') { $n = [int]$ver; if ($n -ge 18) { 2008 + $n } elseif ($n -eq 17) { 2022 } elseif ($n -eq 16) { 2019 } else { $n } } else { 0 }
    } -Descending | Select-Object -First 1 -ExpandProperty FullName
}
$vsRoot = Find-VisualStudio
$cmake = if ($vsRoot) { Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" } else { "" }
if (-not (Test-Path $cmake)) {
  $found = Get-Command cmake -ErrorAction SilentlyContinue
  if ($found) { $cmake = $found.Source }
}
if (-not $cmake) {
  # winget 安装的 CMake 在用户目录里，不在 PATH 上
  $found = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\Kitware.CMake_*" -Recurse -Filter cmake.exe `
      -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($found) { $cmake = $found.FullName }
}
if (-not $cmake) { throw "找不到 cmake：请安装 Visual Studio 生成工具或单独的 CMake" }

# Ninja：VS 自带的路径随版本变化，优先环境变量，其次 PATH / VS 内置 / winget 包，并确保目录在 PATH 上
if (-not $env:EL_NINJA) {
  $ninja = Get-Command ninja -ErrorAction SilentlyContinue
  if (-not $ninja -and $vsRoot) {
    $vsNinja = Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    if (Test-Path $vsNinja) { $env:EL_NINJA = $vsNinja }
  }
  if (-not $env:EL_NINJA -and -not $ninja) {
    $ninjaPkg = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\Ninja-build.Ninja_*" -Recurse -Filter ninja.exe `
        -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($ninjaPkg) { $env:EL_NINJA = $ninjaPkg.FullName }
  } elseif ($ninja) {
    $env:EL_NINJA = $ninja.Source
  }
}
if ($env:EL_NINJA -and (Test-Path $env:EL_NINJA) -and -not (Get-Command ninja -ErrorAction SilentlyContinue)) {
  $ninjaDir = Split-Path $env:EL_NINJA -Parent
  $env:PATH = "$ninjaDir;$env:PATH"
}

# ---- 菜单定义：显示名 / 预设 / 产物分类 / MSVC 架构 ----
$items = @(
  @{ Key = '1';  Text = 'Windows x64   演示台'; Preset = 'win-x64-release';       Tag = 'win-x64';     Kind = 'demo'; MsvcArch = 'x64' },
  @{ Key = '2';  Text = 'Windows x86   演示台'; Preset = 'win-x86-release';       Tag = 'win-x86';     Kind = 'demo'; MsvcArch = 'x86' },
  @{ Key = '3';  Text = 'Windows x64   SDK';   Preset = 'win-x64-sdk';           Tag = 'win-x64';     Kind = 'sdk';  MsvcArch = 'x64' },
  @{ Key = '4';  Text = 'Windows x86   SDK';   Preset = 'win-x86-sdk';           Tag = 'win-x86';     Kind = 'sdk';  MsvcArch = 'x86' },
  @{ Key = '5';  Text = 'Linux   x64   演示台（交叉）'; Preset = 'cross-linux-x64-release';   Tag = 'linux-x64';   Kind = 'demo' },
  @{ Key = '6';  Text = 'Linux   arm64 演示台（交叉）'; Preset = 'cross-linux-arm64-release'; Tag = 'linux-arm64'; Kind = 'demo' },
  @{ Key = '7';  Text = 'Linux   armv7 演示台（交叉）'; Preset = 'cross-linux-armv7-release'; Tag = 'linux-armv7'; Kind = 'demo' },
  @{ Key = '8';  Text = 'Linux   x64   SDK（交叉）';   Preset = 'cross-linux-x64-sdk';       Tag = 'linux-x64';   Kind = 'sdk' },
  @{ Key = '9';  Text = 'Linux   arm64 SDK（交叉）';   Preset = 'cross-linux-arm64-sdk';     Tag = 'linux-arm64'; Kind = 'sdk' },
  @{ Key = '10'; Text = 'Linux   armv7 SDK（交叉）';   Preset = 'cross-linux-armv7-sdk';     Tag = 'linux-armv7'; Kind = 'sdk' }
)

# 预设名 → 构建目录：以 CMakePresets.json 的 binaryDir 为准（sdk-debug 这类目录名与按名字推导的结果不一致）
$script:presetDirs = $null
function Get-BuildDir([string]$PresetName) {
  if ($null -eq $script:presetDirs) {
    $script:presetDirs = @{}
    $presets = Get-Content (Join-Path $root "CMakePresets.json") -Raw | ConvertFrom-Json
    foreach ($preset in $presets.configurePresets) {
      if ($preset.binaryDir) {
        $script:presetDirs[$preset.name] = $preset.binaryDir.Replace('${sourceDir}', ($root -replace '\\', '/'))
      }
    }
  }
  if ($script:presetDirs.ContainsKey($PresetName)) { return ($script:presetDirs[$PresetName] -replace '/', '\') }
  if ($PresetName -notmatch "^(.+)-(release-mt|release|debug|sdk-mt|sdk-debug|sdk)$") { throw "无法从预设名推出目录: $PresetName" }
  return Join-Path $root "build\$($Matches[1])\$($Matches[2])"
}

# 预设名 → 产物分类信息（演示台 / SDK + 平台架构）
function Get-PresetInfo([string]$PresetName) {
  $known = $items | Where-Object { $_.Preset -eq $PresetName } | Select-Object -First 1
  if ($known) { return $known }
  if ($PresetName -notmatch "^(.+?)-(release-mt|release|debug|sdk-mt|sdk-debug|sdk)$") { throw "未知预设: $PresetName" }
  $group = $Matches[1]
  $config = $Matches[2]
  $kind = if ($config -like "sdk*") { "sdk" } else { "demo" }
  $tag = $group -replace "^cross-", ""
  return @{ Preset = $PresetName; Tag = $tag; Kind = $kind; MsvcArch = $(if ($group -eq "win-x86") { "x86" } elseif ($group -eq "win-x64") { "x64" } else { "" }); Config = $config }
}

# MSVC 预设要在 vcvars 环境里跑：Ninja 的目标架构由环境决定
function Invoke-Cmake([string]$PresetName) {
  $info = Get-PresetInfo $PresetName
  $buildDir = Get-BuildDir $PresetName
  if ($Fresh -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }
  Write-Host ""
  Write-Host ">>> $PresetName" -ForegroundColor Cyan
  $effectiveCache = @($Cache)
  if (@($effectiveCache | Where-Object { $_ -like "EL_VERSION_OVERRIDE=*" }).Count -eq 0) {
    # 未显式指定版本覆盖时清空 CMakeCache 中残留的旧 EL_VERSION_OVERRIDE，保证按当前时间刷新版本号
    $effectiveCache += "EL_VERSION_OVERRIDE="
  }
  $cacheArgs = @($effectiveCache | ForEach-Object { "-D$_" })
  if ($info.MsvcArch -ne "") {
    if (-not $vsRoot) { throw "未找到 Visual Studio（需要 Common7\Tools\VsDevCmd.bat）" }
    # VsDevCmd 跨版本稳定（VS2019/2022/2026 都在 Common7\Tools 下），vcvars*.bat 的路径随版本变
    $vsdev = Join-Path $vsRoot "Common7\Tools\VsDevCmd.bat"
    $line = "`"$vsdev`" -arch=$($info.MsvcArch) -host_arch=x64 >nul && `"$cmake`" --preset $PresetName $($cacheArgs -join " ") && `"$cmake`" --build --preset $PresetName"
    cmd /c $line | Out-Host
  } else {
    & $cmake --preset $PresetName @cacheArgs | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "配置失败: $PresetName" }
    & $cmake --build --preset $PresetName | Out-Host
  }
  if ($LASTEXITCODE -ne 0) { throw "构建失败: $PresetName" }
  return @{ Dir = $buildDir; Info = $info }
}

# 交付物分类落盘：dist\<平台-架构>\demo|sdk（非 Release 配置加后缀）
function Publish-Result($Result) {
  $buildDir = $Result.Dir
  $info = $Result.Info
  $config = if ($info.Config) { $info.Config } else { (Get-BuildDir $info.Preset | Split-Path -Leaf) }
  $suffix = if ($config -in @("release", "sdk")) { "" } else { "-$config" }
  if ($info.Kind -eq "demo") {
    $dest = Join-Path $root "dist\$($info.Tag)\demo$suffix"
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    Get-ChildItem $buildDir -Filter "el_demo*" -File | ForEach-Object { Copy-Item $_.FullName $dest -Force }
    foreach ($sub in @("themes", "images")) {
      $from = Join-Path $buildDir $sub
      if (Test-Path $from) { Copy-Item $from (Join-Path $dest $sub) -Recurse -Force }
    }
  } else {
    $dest = if ($InstallPrefix -ne "") { $InstallPrefix } else { Join-Path $root "dist\$($info.Tag)\sdk$suffix" }
    & $cmake --install $buildDir --prefix $dest | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "SDK 安装失败: $($info.Preset)" }
  }
  Write-Host "    产物 -> $dest" -ForegroundColor Green
}

function Build-Presets([string[]]$PresetNames) {
  $results = @()
  $failed = @()
  foreach ($name in $PresetNames) {
    try { $results += Invoke-Cmake $name } catch { $failed += "$name -> $($_.Exception.Message)" }
  }
  foreach ($r in $results) { Publish-Result $r }
  if ($failed.Count -gt 0) {
    Write-Host ""
    Write-Host "以下目标失败（其余已照常完成）:" -ForegroundColor Yellow
    $failed | ForEach-Object { Write-Host "  $_" -ForegroundColor Yellow }
    return $false
  }
  return $true
}

# ---- 命令行直构 ----
if ($Preset.Count -gt 0) {
  $ok = Build-Presets $Preset
  if (-not $ok) { throw "存在构建失败的目标" }
  Write-Host ""
  Write-Host "完成：$($Preset -join ", ")" -ForegroundColor Green
  return
}

# ---- 菜单 ----
while ($true) {
  Write-Host ""
  Write-Host "=========== elcpp 构建 ===========" -ForegroundColor Cyan
  foreach ($it in $items) { Write-Host ("  {0,2}) {1}" -f $it.Key, $it.Text) }
  Write-Host "  11) 全部 Windows（演示台 + SDK）"
  Write-Host "  12) 全部 Linux（演示台 + SDK，交叉）"
  Write-Host "  13) 全部（1-10）"
  Write-Host "  14) 打包 Linux deb（x64 / amd64）"
  Write-Host "  15) 打包 Linux deb（arm64）"
  Write-Host "   0) 退出"
  $choice = Read-Host "请选择"
  if ($choice -eq "0" -or $choice -eq "") { return }
  # 打包走独立脚本：需要该目标已构建过演示台
  if ($choice -eq "14" -or $choice -eq "15") {
    $tag = if ($choice -eq "14") { "linux-x64" } else { "linux-arm64" }
    try { & (Join-Path $root "tools\package\build-deb.ps1") -Tag $tag | Out-Host }
    catch { Write-Host $_.Exception.Message -ForegroundColor Red }
    Write-Host ""
    Read-Host "回车返回菜单" | Out-Null
    continue
  }
  $selected = switch ($choice) {
    "1" { @("win-x64-release") }
    "2" { @("win-x86-release") }
    "3" { @("win-x64-sdk") }
    "4" { @("win-x86-sdk") }
    "5" { @("cross-linux-x64-release") }
    "6" { @("cross-linux-arm64-release") }
    "7" { @("cross-linux-armv7-release") }
    "8" { @("cross-linux-x64-sdk") }
    "9" { @("cross-linux-arm64-sdk") }
    "10" { @("cross-linux-armv7-sdk") }
    "11" { @("win-x64-release", "win-x86-release", "win-x64-sdk", "win-x86-sdk") }
    "12" { @("cross-linux-x64-release", "cross-linux-arm64-release", "cross-linux-armv7-release", "cross-linux-x64-sdk", "cross-linux-arm64-sdk", "cross-linux-armv7-sdk") }
    "13" { @("win-x64-release", "win-x86-release", "win-x64-sdk", "win-x86-sdk", "cross-linux-x64-release", "cross-linux-arm64-release", "cross-linux-armv7-release", "cross-linux-x64-sdk", "cross-linux-arm64-sdk", "cross-linux-armv7-sdk") }
    default { Write-Host "无效选项" -ForegroundColor Yellow; continue }
  }
  try { Build-Presets $selected } catch { Write-Host $_.Exception.Message -ForegroundColor Red }
  Write-Host ""
  Read-Host "回车返回菜单" | Out-Null
}
