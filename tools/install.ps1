param(
    [Parameter(Mandatory = $true)][string]$Target,
    [switch]$Force
)

# 把 bin\ 下的改造版 TrafficMonitor 安装到 $Target，覆盖前先备份同名文件。

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $here 'bin'

if (-not (Test-Path $bin)) { throw "找不到 $bin" }
if (-not (Test-Path $Target)) { New-Item -ItemType Directory -Path $Target -Force | Out-Null }

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$backup = Join-Path $Target ("backup-" + $stamp)

# 1. 停掉正在运行的实例
$proc = Get-Process TrafficMonitor -ErrorAction SilentlyContinue
if ($proc) {
    Write-Host "停止正在运行的 TrafficMonitor (PID $($proc.Id -join ','))"
    $proc | Stop-Process -Force
    Start-Sleep -Seconds 2
}

# 2. 备份将被覆盖的文件
$files = Get-ChildItem $bin -Recurse -File
$needBackup = $files | Where-Object { Test-Path (Join-Path $Target $_.FullName.Substring($bin.Length + 1)) }
if ($needBackup) {
    New-Item -ItemType Directory -Path $backup -Force | Out-Null
    foreach ($f in $needBackup) {
        $rel = $f.FullName.Substring($bin.Length + 1)
        $dst = Join-Path $backup $rel
        New-Item -ItemType Directory -Path (Split-Path $dst -Parent) -Force | Out-Null
        Copy-Item (Join-Path $Target $rel) $dst -Force
    }
    Write-Host "已备份 $($needBackup.Count) 个文件到 $backup"
}

# 3. 拷贝
foreach ($f in $files) {
    $rel = $f.FullName.Substring($bin.Length + 1)
    $dst = Join-Path $Target $rel
    New-Item -ItemType Directory -Path (Split-Path $dst -Parent) -Force | Out-Null
    if ((Test-Path $dst) -and -not $Force) {
        Write-Host "跳过已存在（-Force 可覆盖）: $rel"
        continue
    }
    Copy-Item $f.FullName $dst -Force
    Write-Host "安装 $rel"
}

# 4. 启动
Start-Process (Join-Path $Target 'TrafficMonitor.exe') -WorkingDirectory $Target
Write-Host "完成。若温度显示 --，请用管理员身份重新运行。"
