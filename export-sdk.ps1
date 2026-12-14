# 导出独立的二进制静态 SDK（上层只拿 include + libelcpp.a + cmake 配置）。
# 用法：
#   .\export-sdk.ps1 -Arch x64 -Config release
#   .\export-sdk.ps1 -Arch x86 -Config release-mt -OutDir .\out\elcpp-sdk
#   .\export-sdk.ps1 -Arch x64 -Config debug-and-release
#
# 实际构建走 build.ps1 的同名逻辑，产物默认落在 dist\<平台-架构>\sdk。
param(
  [ValidateSet("x64", "x86")][string]$Arch = "x64",
  [ValidateSet("release", "release-mt", "debug", "debug-and-release", "all")][string]$Config = "release",
  [string]$OutDir = "",
  [string]$Version = "",
  [switch]$Fresh
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

# 平台名 → 预设前缀与构建目录：win-x86 / win-x64
$base = if ($Arch -eq "x86") { "win-x86" } else { "win-x64" }

# 配置名 → 预设后缀（都是 SDK 预设，关 LTCG 以便 ar -M 合并）
$cfgMap = @{ "release" = "sdk"; "release-mt" = "sdk-mt"; "debug" = "sdk-debug" }
$cfgList = @(switch ($Config) {
  "all" { "release", "release-mt", "debug" }
  "debug-and-release" { "release", "debug" }
  default { $Config }
})
if ($Config -in @("all", "debug-and-release") -and $Version -eq "") {
  # Debug 与 Release 打进同一个 SDK，版本号必须一致
  $Version = (Get-Date).ToString("yy.MMdd.HHmm")
}

# 目标输出目录：单 Release 落 dist\<平台-架构>\sdk，其余按配置区分；-OutDir 时直装到指定目录
$suffix = if ($cfgList.Count -eq 1 -and $cfgList[0] -eq "release") { "" } else { "-" + $Config }
$dest = if ($OutDir -eq "") { Join-Path $root "dist\$base\sdk$suffix" } else { $OutDir }
if (-not [System.IO.Path]::IsPathRooted($dest)) { $dest = Join-Path $root $dest }

$verFile = ""
foreach ($cfg in $cfgList) {
  $preset = "$base-$($cfgMap[$cfg])"
  # 必须用哈希表展开（命名参数）；显式透传 EL_VERSION_OVERRIDE（空串即清掉 CMakeCache 残留版本并按当前时间刷新）
  $buildArgs = @{
    Preset        = @($preset)
    Cache         = @("EL_VERSION_OVERRIDE=$Version")
    InstallPrefix = $dest
  }
  if ($Fresh) { $buildArgs.Fresh = $true }
  & (Join-Path $root "build.ps1") @buildArgs
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
  $verFile = Join-Path $root "build\$base\$($cfgMap[$cfg])\generated\el_version.cmake"
}

# 读出版本号
$sdkVersion = ""
if (Test-Path $verFile) {
  $m = Select-String -Path $verFile -Pattern 'EL_VERSION_STRING "([^"]+)"' | Select-Object -First 1
  if ($m) { $sdkVersion = $m.Matches[0].Groups[1].Value }
}
if ($sdkVersion -eq "") { throw "读不到生成版本号：$verFile" }

Write-Host ""
Write-Host "elcpp SDK 已导出" -ForegroundColor Green
Write-Host "  版本 : $sdkVersion"
Write-Host "  架构 : $Arch"
Write-Host "  配置 : $Config"
Write-Host "  路径 : $dest"
Get-ChildItem (Join-Path $dest "lib\*.lib") -ErrorAction SilentlyContinue | ForEach-Object {
  Write-Host ("  库   : {0} ({1} MB)" -f $_.Name, [math]::Round($_.Length / 1MB, 2))
}
