# EZZ BOIII v3.1.0 简体中文汉化 · 一键安装脚本
# 适用：Windows 10/11；已安装《使命召唤：黑色行动 3》（Steam 版）并运行过 BOIII 客户端。
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcExe = Join-Path $here 'boiii.exe'
$srcLauncherDir = Join-Path $here 'launcher'
$srcHtml = Join-Path $srcLauncherDir 'main.html'
$srcJs = Join-Path $srcLauncherDir 'main.js'

function Stop-WithMessage([string]$msg) {
  Write-Host ''
  Write-Host $msg -ForegroundColor Yellow
  Write-Host ''
  exit 1
}

Write-Host ''
Write-Host '=================================================' -ForegroundColor DarkGray
Write-Host '  EZZ BOIII v3.1.0 简体中文汉化 - 一键安装' -ForegroundColor Cyan
Write-Host '=================================================' -ForegroundColor DarkGray
Write-Host ''

if (-not (Test-Path -LiteralPath $srcExe)) {
  Stop-WithMessage '本目录缺少 boiii.exe，请先把压缩包完整解压到一个文件夹，再运行本脚本。'
}
if (-not (Test-Path -LiteralPath $srcHtml) -or -not (Test-Path -LiteralPath $srcJs)) {
  Stop-WithMessage '本目录缺少 launcher\main.html 或 main.js，请先把压缩包完整解压，再运行本脚本。'
}

# ---------------- 1. 定位游戏目录 ----------------
function Test-GameDir([string]$p) {
  if ([string]::IsNullOrWhiteSpace($p)) { return $false }
  try { return (Test-Path -LiteralPath (Join-Path $p 'BlackOps3.exe')) } catch { return $false }
}

$candidates = New-Object System.Collections.Generic.List[string]

# 1) 当前目录与脚本所在目录（含上两级）
foreach ($base in @((Get-Location).Path, $here)) {
  $d = $base
  for ($i = 0; $i -lt 3; $i++) {
    if (-not $d) { break }
    if (Test-GameDir $d) { $candidates.Add($d); break }
    $parent = Split-Path -Parent $d
    if (-not $parent -or $parent -eq $d) { break }
    $d = $parent
  }
}

# 2) BOIII 自己记录的路径
$boiiiLocal = Join-Path $env:LOCALAPPDATA 'boiii'
$gpFile = Join-Path $boiiiLocal 'user\game_path.txt'
if (Test-Path -LiteralPath $gpFile) {
  try {
    $p = [System.IO.File]::ReadAllText($gpFile).Trim()
    if (Test-GameDir $p) { $candidates.Add($p) }
  } catch {}
}

# 3) Steam 默认路径
$defPath = 'C:\Program Files (x86)\Steam\steamapps\common\Call of Duty Black Ops III'
if (Test-GameDir $defPath) { $candidates.Add($defPath) }

# 4) 注册表里的 Steam 路径 + libraryfolders.vdf 里的库目录
foreach ($key in @('HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam')) {
  try {
    $item = Get-ItemProperty -LiteralPath $key -ErrorAction Stop
    $steam = $item.SteamPath
    if (-not $steam) { $steam = $item.InstallPath }
    if (-not $steam) { continue }
    $steam = $steam.Replace('/', '\')
    $g = Join-Path $steam 'steamapps\common\Call of Duty Black Ops III'
    if (Test-GameDir $g) { $candidates.Add($g) }
    $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path -LiteralPath $vdf) {
      foreach ($line in (Get-Content -LiteralPath $vdf -ErrorAction SilentlyContinue)) {
        if ($line -match '"path"\s+"([^"]+)"') {
          $lib = $matches[1].Replace('\\', '\')
          $g2 = Join-Path $lib 'steamapps\common\Call of Duty Black Ops III'
          if (Test-GameDir $g2) { $candidates.Add($g2) }
        }
      }
    }
  } catch {}
}

$gameDir = $null
foreach ($c in $candidates) {
  if ($c) { $gameDir = $c; break }
}

if (-not $gameDir) {
  Write-Host '没有自动找到《黑色行动 3》的游戏目录。' -ForegroundColor Yellow
  Write-Host '请把游戏文件夹粘贴到下面（也可以把文件夹直接拖进本窗口），再按回车：'
  Write-Host '  例如：E:\steam\steamapps\common\Call of Duty Black Ops III'
  for ($try = 0; $try -lt 5; $try++) {
    $input = Read-Host '游戏目录'
    if ([string]::IsNullOrWhiteSpace($input)) { continue }
    $input = $input.Trim().Trim('"').Trim("'")
    if (Test-GameDir $input) { $gameDir = $input; break }
    Write-Host '该目录下没有找到 BlackOps3.exe，请重新输入。' -ForegroundColor Red
  }
  if (-not $gameDir) { Stop-WithMessage '未找到游戏目录，安装已取消。' }
}

# ---------------- 2. 确认启动器数据已下载过 ----------------
$launcherDir = Join-Path $boiiiLocal 'data\launcher'
if (-not (Test-Path -LiteralPath (Join-Path $launcherDir 'main.html'))) {
  Write-Host ''
  Write-Host "还没有找到启动器数据目录：$launcherDir" -ForegroundColor Yellow
  Write-Host '请先按下面步骤做一次，然后再运行本脚本：'
  Write-Host '  1) 把本目录里的 boiii.exe 复制到游戏目录，覆盖原来的 boiii.exe'
  Write-Host '  2) 双击启动 boiii.exe 一次，等它把初始数据下载完、出现启动器窗口'
  Write-Host '     （这一步可能会自动变回英文版，没关系）'
  Write-Host '  3) 完全关闭 boiii.exe，再重新运行本脚本'
  Stop-WithMessage '现在还不能安装：请先完成上面的 3 步。'
}

# ---------------- 3. 确认程序没在运行 ----------------
foreach ($pn in @('boiii', 'BlackOps3')) {
  $procs = Get-Process -Name $pn -ErrorAction SilentlyContinue
  if ($procs) {
    Stop-WithMessage "检测到 $pn 正在运行，请先完全关闭它（启动器和游戏），再重新运行本脚本。"
  }
}

# ---------------- 4. 复制文件（原版先备份成 *.en.bak） ----------------
function Install-OneFile([string]$src, [string]$dst) {
  $dir = Split-Path -Parent $dst
  if (-not (Test-Path -LiteralPath $dir)) {
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
  }
  $srcHash = (Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash
  if (Test-Path -LiteralPath $dst) {
    $dstHash = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash
    if ($dstHash -eq $srcHash) { return $false }
    $bak = $dst + '.en.bak'
    if (-not (Test-Path -LiteralPath $bak)) {
      Copy-Item -LiteralPath $dst -Destination $bak -Force
    }
  }
  Copy-Item -LiteralPath $src -Destination $dst -Force
  return $true
}

$changed = @()
if (Install-OneFile $srcExe (Join-Path $gameDir 'boiii.exe')) { $changed += 'boiii.exe（游戏目录）' }
if (Install-OneFile $srcHtml (Join-Path $launcherDir 'main.html')) { $changed += 'main.html（启动器界面）' }
if (Install-OneFile $srcJs (Join-Path $launcherDir 'main.js')) { $changed += 'main.js（启动器脚本）' }

# ---------------- 5. 关闭自动更新（防止被官方英文版覆盖） ----------------
$playerDir = Join-Path $gameDir 'boiii_players'
if (-not (Test-Path -LiteralPath $playerDir)) {
  New-Item -ItemType Directory -Path $playerDir -Force | Out-Null
}
$propPath = Join-Path $playerDir 'properties.json'

$outer = $null
if (Test-Path -LiteralPath $propPath) {
  try {
    $txt = [System.IO.File]::ReadAllText($propPath, [System.Text.Encoding]::UTF8)
    if ($txt -and $txt.Trim()) { $outer = $txt | ConvertFrom-Json }
  } catch { $outer = $null }
}
if ($null -eq $outer) { $outer = New-Object PSObject }

$innerObj = $null
try {
  $old = $outer.launcherUiSettings
  if ($old) { $innerObj = $old | ConvertFrom-Json }
} catch { $innerObj = $null }
if ($null -eq $innerObj) { $innerObj = New-Object PSObject }

$innerObj | Add-Member -NotePropertyName 'autoUpdate' -NotePropertyValue $false -Force
$innerStr = $innerObj | ConvertTo-Json -Compress -Depth 20
$outer | Add-Member -NotePropertyName 'launcherUiSettings' -NotePropertyValue $innerStr -Force
$outerJson = $outer | ConvertTo-Json -Compress -Depth 20
[System.IO.File]::WriteAllText($propPath, $outerJson, (New-Object System.Text.UTF8Encoding($false)))

# ---------------- 6. 自检 ----------------
$ok = $true
foreach ($pair in @(
    @($srcExe, (Join-Path $gameDir 'boiii.exe')),
    @($srcHtml, (Join-Path $launcherDir 'main.html')),
    @($srcJs, (Join-Path $launcherDir 'main.js'))
  )) {
  $h1 = (Get-FileHash -LiteralPath $pair[0] -Algorithm SHA256).Hash
  $h2 = (Get-FileHash -LiteralPath $pair[1] -Algorithm SHA256).Hash
  if ($h1 -ne $h2) { $ok = $false; Write-Host "校验失败：$($pair[1])" -ForegroundColor Red }
}
try {
  $chk = [System.IO.File]::ReadAllText($propPath, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
  $chkInner = $chk.launcherUiSettings | ConvertFrom-Json
  if ($chkInner.autoUpdate -ne $false) { $ok = $false; Write-Host '校验失败：自动更新开关未写入' -ForegroundColor Red }
} catch { $ok = $false; Write-Host '校验失败：properties.json 无法解析' -ForegroundColor Red }

# ---------------- 7. 结果 ----------------
Write-Host ''
if ($ok) {
  Write-Host '安装完成！' -ForegroundColor Green
} else {
  Write-Host '安装过程出现异常，请把上面的报错信息截图发回。' -ForegroundColor Red
}
if ($changed.Count -gt 0) {
  Write-Host '本次已更新：'
  foreach ($c in $changed) { Write-Host "  - $c" }
} else {
  Write-Host '文件本来就是汉化版，无需改动。'
}
Write-Host "游戏目录：$gameDir"
Write-Host "启动器数据：$launcherDir"
Write-Host '已关闭「启动时检查更新」（否则官方更新会把汉化覆盖回英文）。'
Write-Host '原版文件已在同目录备份为 *.en.bak。'
Write-Host ''
Write-Host '现在可以启动 boiii.exe，界面应为简体中文。' -ForegroundColor Cyan
Write-Host ''
if (-not $ok) { exit 1 }
