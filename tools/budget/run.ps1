# 预算校验：exe 体积、空窗内存、帧耗时（15 §5）。
# 只做采集与比较，不做任何自动调优。
param(
  [string]$Scene = "all",
  [int]$Repeat = 3,
  [ValidateSet("x64", "x86")][string]$Arch = "x64",
  [string]$Baseline = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))

# 架构决定产物目录、报告名与基线：两套架构各记各的，互不覆盖
if ($Arch -eq "x86") {
  $exeDir = "win-x86/release"
  $suffix = "-x86"
  if ($Baseline -eq "") { $Baseline = "tools/budget/budget-baseline-x86.json" }
} else {
  $exeDir = "win-x64/release"
  $suffix = ""
  if ($Baseline -eq "") { $Baseline = "tools/budget/budget-baseline.json" }
}
$exe = Join-Path $root "build/$exeDir/el_demo.exe"
if (!(Test-Path $exe)) {
  Write-Error "缺少 $Arch 产物：$exe（先跑 ./build.ps1 -Preset win-$Arch-release）"
}

function Get-Size {
  param($path)
  if (Test-Path $path) { (Get-Item $path).Length } else { 0 }
}

$report = [ordered]@{}
$report.arch = $Arch
$report.scene = $Scene
$report.exe_bytes = Get-Size $exe
# 内存与帧耗时由 el_demo --budget 自行采样并打印 key=value 行。
# el_demo 按 GUI 子系统链接（双击不带控制台），& 调用不会等待进程退出，这里显式等待并抓 stdout
$tmpOut = Join-Path ([System.IO.Path]::GetTempPath()) "el_budget_$PID.txt"
Start-Process -FilePath $exe -ArgumentList "--budget" -Wait -NoNewWindow -RedirectStandardOutput $tmpOut | Out-Null
$lines = Get-Content $tmpOut -ErrorAction SilentlyContinue
Remove-Item $tmpOut -Force -ErrorAction SilentlyContinue
foreach ($line in $lines) {
  if ($line -match '^([a-z_]+)=(-?[0-9.]+)$') { $report[$Matches[1]] = [double]$Matches[2] }
}

$json = $report | ConvertTo-Json -Depth 4
$outFile = Join-Path $root "dist/reports/budget-report$suffix.json"
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outFile) | Out-Null
$json | Set-Content -Encoding utf8 $outFile
Write-Host $json

# 32 位额外判定：2GB 地址空间留 25% 余量，防止多窗口把私有字节吃满
if ($Arch -eq "x86" -and $report.Contains("private_bytes") -and $report["private_bytes"] -gt 1.5GB) {
  Write-Host "FAIL private_bytes: $($report['private_bytes']) > 1.5GB（32 位地址空间上限）"
  exit 1
}

$basePath = Join-Path $root $Baseline
if (Test-Path $basePath) {
  $base = Get-Content $basePath -Raw | ConvertFrom-Json
  $fail = $false
  foreach ($p in $base.PSObject.Properties) {
    if ($report.Contains($p.Name) -and $p.Value -gt 0) {
      $cur = [double]$report[$p.Name]
      if ($cur -gt [double]$p.Value * 1.2) {
        Write-Host "FAIL $($p.Name): $cur > $($p.Value) * 1.2"
        $fail = $true
      }
    }
  }
  if ($fail) { exit 1 }
}
Write-Host "budget ok ($Arch) -> $outFile"
