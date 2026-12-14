# 把 Linux 演示台打成 deb 安装包（附带免安装 tar.gz）。
#
#   .\build-deb.ps1 -Tag linux-x64      # 用 dist\linux-x64\demo 的产物打包（架构 amd64）
#   .\build-deb.ps1 -Tag linux-arm64
#
# 纯 PowerShell 生成 ustar + gzip 与 ar 归档：Windows 上没有 dpkg-deb，同时要保证权限位正确。
param(
  [Parameter(Mandatory = $true)][ValidateSet("linux-x64", "linux-arm64", "linux-armv7")][string]$Tag,
  [string]$Version = ""
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))

$archMap = @{ "linux-x64" = "amd64"; "linux-arm64" = "arm64"; "linux-armv7" = "armhf" }
$arch = $archMap[$Tag]
$pkgName = "elcpp-studio"

# 产物优先取 dist（交付物），没有再回落到 build
$demoDir = Join-Path $root "dist\$Tag\demo"
if (-not (Test-Path (Join-Path $demoDir "el_demo"))) { $demoDir = Join-Path $root "build\cross-$Tag\release" }
if (-not (Test-Path (Join-Path $demoDir "el_demo"))) { throw "找不到 $Tag 的 Linux 产物，先跑 build.ps1 -Preset cross-$Tag-release" }

if ($Version -eq "") {
  $verFile = Join-Path $root "build\cross-$Tag\release\generated\el_version.cmake"
  if (Test-Path $verFile) {
    $m = Select-String -Path $verFile -Pattern 'EL_VERSION_STRING "([^"]+)"' | Select-Object -First 1
    if ($m) { $Version = $m.Matches[0].Groups[1].Value }
  }
}
if ($Version -eq "") { throw "读不到版本号，用 -Version 指定" }

$iconDir = Join-Path $root "res\icons"
$desktop = Join-Path $root "packaging\linux\elcpp-studio.desktop"
$work = Join-Path $root "build\package\$Tag"
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
$stage = Join-Path $work "root"
$appDir = Join-Path $stage "usr\lib\elcpp-studio"
New-Item -ItemType Directory -Force -Path $appDir | Out-Null

# ---- 文件树 ----
Copy-Item (Join-Path $demoDir "el_demo") (Join-Path $appDir "el_demo")
foreach ($sub in @("themes", "images")) {
  $from = Join-Path $demoDir $sub
  if (Test-Path $from) { Copy-Item $from (Join-Path $appDir $sub) -Recurse -Force }
}
# /usr/bin 放一层包装脚本：应用按 /proc/self/exe 锚定工作目录，资源仍在真实二进制旁边
New-Item -ItemType Directory -Force -Path (Join-Path $stage "usr\bin") | Out-Null
Set-Content -Path (Join-Path $stage "usr\bin\el_demo") -Value "#!/bin/sh`nexec /usr/lib/elcpp-studio/el_demo `"`$@`"" -NoNewline -Encoding utf8NoBOM

New-Item -ItemType Directory -Force -Path (Join-Path $stage "usr\share\applications") | Out-Null
Copy-Item $desktop (Join-Path $stage "usr\share\applications\elcpp-studio.desktop")
foreach ($size in @(48, 64, 128, 256, 512)) {
  $dst = Join-Path $stage "usr\share\icons\hicolor\${size}x${size}\apps"
  New-Item -ItemType Directory -Force -Path $dst | Out-Null
  Copy-Item (Join-Path $iconDir "elcpp-studio-$size.png") (Join-Path $dst "elcpp-studio.png")
}
$docDir = Join-Path $stage "usr\share\doc\elcpp-studio"
New-Item -ItemType Directory -Force -Path $docDir | Out-Null
Set-Content -Path (Join-Path $docDir "copyright") -Encoding utf8NoBOM -Value @(
  "elcpp Studio —— 声明式 C++20 UI 框架演示台",
  "构建于 $Version（$arch），程序与资源在 /usr/lib/elcpp-studio。"
)

# ---- DEBIAN/control ----
$installedKb = [math]::Round(((Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum) / 1024)
$control = @(
  "Package: $pkgName"
  "Version: $Version"
  "Architecture: $arch"
  "Maintainer: elcpp <elcpp@localhost>"
  "Installed-Size: $installedKb"
  "Section: utils"
  "Priority: optional"
  "Depends: libcairo2, libpango-1.0-0, libpangocairo-1.0-0, libx11-6, libxext6, libxrandr2, libxcursor1, libxkbcommon0, libdbus-1-3"
  "Description: elcpp Studio 演示台"
  " 声明式 C++20 UI 框架的可交互演示：组件规范、万行表格工作台与布局基准。"
  " 渲染走 Cairo + Pango，窗口走 X11。"
) -join "`n"
$controlDir = Join-Path $work "control"
New-Item -ItemType Directory -Force -Path $controlDir | Out-Null
Set-Content -Path (Join-Path $controlDir "control") -Value ($control + "`n") -NoNewline -Encoding utf8NoBOM

# ---- ustar + gzip ----
function Octal([int64]$Value, [int]$Width) { return [Convert]::ToString($Value, 8).PadLeft($Width, "0") }

function Write-TarGz([string]$SourceRoot, [string]$OutFile, [hashtable]$ModeOverride) {
  $ms = New-Object System.IO.MemoryStream
  $gz = New-Object System.IO.Compression.GZipStream($ms, [System.IO.Compression.CompressionLevel]::Optimal, $true)
  $entries = Get-ChildItem $SourceRoot -Recurse -Force | Sort-Object { $_.FullName.Length }
  foreach ($item in $entries) {
    $rel = $item.FullName.Substring($SourceRoot.Length).TrimStart("\").Replace("\", "/")
    $isDir = $item.PSIsContainer
    $name = if ($isDir) { $rel + "/" } else { $rel }
    $mode = 33188   # 0100644
    if ($isDir) { $mode = 16877 } elseif ($ModeOverride.ContainsKey($rel)) { $mode = $ModeOverride[$rel] }   # 040755 / 0100755
    $content = if ($isDir) { [byte[]]@() } else { [System.IO.File]::ReadAllBytes($item.FullName) }
    $header = New-Object byte[] 512
    [Array]::Copy([System.Text.Encoding]::UTF8.GetBytes($name), 0, $header, 0, $name.Length)
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes((Octal $mode 7)), 0, $header, 100, 7)
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes((Octal 0 7)), 0, $header, 108, 7)
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes((Octal 0 7)), 0, $header, 116, 7)
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes((Octal $content.Length 11)), 0, $header, 124, 11)
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes((Octal ([DateTimeOffset]::UtcNow.ToUnixTimeSeconds()) 11)), 0, $header, 136, 11)
    for ($i = 148; $i -lt 156; $i++) { $header[$i] = 32 }   # 校验和字段先填空格
    $header[156] = if ($isDir) { [byte]53 } else { [byte]48 }
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes("ustar"), 0, $header, 257, 5)
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes("00"), 0, $header, 263, 2)
    $sum = 0; foreach ($b in $header) { $sum += $b }
    [Array]::Copy([System.Text.Encoding]::ASCII.GetBytes((Octal $sum 6)), 0, $header, 148, 6)
    $header[154] = 0; $header[155] = 32
    $gz.Write($header, 0, 512)
    if (-not $isDir) {
      $gz.Write($content, 0, $content.Length)
      $pad = (512 - ($content.Length % 512)) % 512
      if ($pad -gt 0) { $gz.Write((New-Object byte[] $pad), 0, $pad) }
    }
  }
  $gz.Write((New-Object byte[] 1024), 0, 1024)
  $gz.Dispose()
  [System.IO.File]::WriteAllBytes($OutFile, $ms.ToArray())
  $ms.Dispose()
}

# ---- ar 归档：debian-binary / control.tar.gz / data.tar.gz ----
function Write-Ar([hashtable[]]$Members, [string]$OutFile) {
  $ms = New-Object System.IO.MemoryStream
  $magic = [System.Text.Encoding]::ASCII.GetBytes("!<arch>" + [char]10)
  $ms.Write($magic, 0, $magic.Length)
  foreach ($m in $Members) {
    $bytes = $m.Data
    $header = ("{0,-16}{1,-12}{2,-6}{3,-6}{4,-8}{5,-10}" -f ($m.Name + "/"), "0", "0", "0", "100644", $bytes.Length) + ([char]0x60) + [char]10
    $hbar = [System.Text.Encoding]::ASCII.GetBytes($header)
    $ms.Write($hbar, 0, $hbar.Length)
    $ms.Write($bytes, 0, $bytes.Length)
    if ($bytes.Length % 2 -eq 1) { $ms.WriteByte(10) }
  }
  [System.IO.File]::WriteAllBytes($OutFile, $ms.ToArray())
  $ms.Dispose()
}

$dataTar = Join-Path $work "data.tar.gz"
$ctrlTar = Join-Path $work "control.tar.gz"
Write-TarGz $stage $dataTar @{ "usr/bin/el_demo" = 33261; "usr/lib/elcpp-studio/el_demo" = 33261 }   # 0100755
Write-TarGz $controlDir $ctrlTar @{}

$outDir = Join-Path $root "dist\$Tag\package"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$debFile = Join-Path $outDir "$pkgName`_$Version`_$arch.deb"
Write-Ar @(
  @{ Name = "debian-binary"; Data = [System.Text.Encoding]::ASCII.GetBytes("2.0" + [char]10) },
  @{ Name = "control.tar.gz"; Data = [System.IO.File]::ReadAllBytes($ctrlTar) },
  @{ Name = "data.tar.gz"; Data = [System.IO.File]::ReadAllBytes($dataTar) }
) $debFile

Copy-Item $dataTar (Join-Path $outDir "$pkgName-$Version-$arch.tar.gz") -Force

Write-Host ""
Write-Host "已生成安装包" -ForegroundColor Green
Write-Host "  deb      : $debFile ($([math]::Round((Get-Item $debFile).Length/1MB,1)) MB)"
Write-Host "  免安装包 : $outDir\$pkgName-$Version-$arch.tar.gz"
Write-Host "  版本/架构: $Version / $arch"
