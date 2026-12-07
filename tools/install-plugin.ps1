# 把 RainDoll.aex 安装到 After Effects 的 Plug-ins 目录。
#
# 双窗口说明：
#   - 第一次运行会把脚本自己提升为管理员（弹 Windows 的 UAC 提示）；
#   - 因为 After Effects 装在 Program Files 下，没有管理员权限无法写入。
#
# 参数：
#   -Uninstall   从 Plug-ins\Rig 移除插件文件
#
# 这个脚本同时支持 Windows PowerShell 5.1 和 PowerShell 7。

param(
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$pluginFileName = 'RainDoll.aex'
$repoRoot = Split-Path -Parent $PSScriptRoot

function Write-Step([string]$message) {
    Write-Host "[RainDoll 安装] $message"
}

function Test-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# 找到 After Effects 2026（或更新版本）的 Plug-ins 目录。
function Find-AePluginsDirectory {
    $adobeRoots = @()
    if ($env:ProgramFiles) {
        $adobeRoots += Join-Path $env:ProgramFiles 'Adobe'
    }
    if (${env:ProgramFiles(x86)}) {
        $adobeRoots += Join-Path ${env:ProgramFiles(x86)} 'Adobe'
    }

    $installations = @()
    foreach ($adobeRoot in $adobeRoots) {
        if (-not (Test-Path $adobeRoot)) { continue }
        $installations += Get-ChildItem $adobeRoot -Directory -Filter 'Adobe After Effects *' -ErrorAction SilentlyContinue
    }
    if (-not $installations) {
        return $null
    }

    # 版本号大的优先（目录名形如 "Adobe After Effects 2026"）。
    $ordered = $installations | Sort-Object Name -Descending
    foreach ($installation in $ordered) {
        $plugins = Join-Path $installation.FullName 'Support Files\Plug-ins'
        if (Test-Path $plugins) {
            return $plugins
        }
    }
    return $null
}

# 找不到可直接安装的插件文件时，尝试从几个可能的位置找。
function Find-BuiltPlugin {
    $candidates = @(
        (Join-Path $repoRoot "build\bin\$pluginFileName"),
        (Join-Path $repoRoot "build\ae\Release\$pluginFileName"),
        (Join-Path $repoRoot "build\ae\Debug\$pluginFileName")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path $candidate) {
            return $candidate
        }
    }
    return $null
}

# ---- 第一步：需要管理员权限，否则重启自己 ----
if (-not (Test-Administrator)) {
    Write-Step '需要管理员权限（After Effects 安装在 Program Files 里），正在弹出授权提示...'
    $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    if ($Uninstall) {
        $arguments += '-Uninstall'
    }
    try {
        $null = Start-Process -FilePath 'powershell.exe' -ArgumentList $arguments -Verb RunAs -Wait
    }
    catch {
        Write-Step '没有获得管理员权限，操作已取消。'
        Read-Host '按回车键关闭'
        exit 1
    }
    exit 0
}

# ---- 第二步：找到 AE 的 Plug-ins 目录 ----
$pluginsDirectory = Find-AePluginsDirectory
if (-not $pluginsDirectory) {
    Write-Step '没有找到 After Effects 的 Plug-ins 目录。'
    Write-Step '请确认已安装 After Effects 2026，或按 docs/BUILD.md 手动复制。'
    Read-Host '按回车键关闭'
    exit 1
}
Write-Step "After Effects 插件目录: $pluginsDirectory"

$targetDirectory = Join-Path $pluginsDirectory 'Rig'
$targetFile = Join-Path $targetDirectory $pluginFileName
$legacyFile = Join-Path $targetDirectory 'Rig.aex'

# ---- 安装或卸载之前关闭 AE ----
$running = Get-Process -Name 'AfterFX' -ErrorAction SilentlyContinue
if ($running) {
    Write-Step 'After Effects 正在运行。请先完全关闭 After Effects，再重新运行本脚本。'
    Read-Host '按回车键关闭'
    exit 1
}

if ($Uninstall) {
    foreach ($fileToUninstall in @($targetFile, $legacyFile)) {
        if (Test-Path -LiteralPath $fileToUninstall -PathType Leaf) {
            Remove-Item -LiteralPath $fileToUninstall
            Write-Step "已卸载: $fileToUninstall"
        }
    }
    Write-Step '请重新启动 After Effects 生效。'
    Read-Host '按回车键关闭'
    exit 0
}

$sourceFile = Find-BuiltPlugin
if (-not $sourceFile) {
    Write-Step '没有找到编译好的 RainDoll.aex。请先按 docs/BUILD.md 编译，'
    Write-Step '编译成功后再运行本脚本。'
    Read-Host '按回车键关闭'
    exit 1
}

New-Item -ItemType Directory -Path $targetDirectory -Force | Out-Null
Copy-Item -LiteralPath $sourceFile -Destination $targetFile -Force
if ((Get-FileHash -LiteralPath $targetFile).Hash -ne (Get-FileHash -LiteralPath $sourceFile).Hash) {
    throw '安装文件校验失败。'
}
if (Test-Path -LiteralPath $legacyFile -PathType Leaf) {
    # These files use the same AE match name, so only the renamed binary may be loaded.
    $legacyBackup = "$legacyFile.$([guid]::NewGuid().ToString('N')).bak"
    try {
        Move-Item -LiteralPath $legacyFile -Destination $legacyBackup
    }
    catch {
        Remove-Item -LiteralPath $targetFile
        throw
    }
    Write-Step "旧版备份: $legacyBackup"
}

$file = Get-Item $targetFile
Write-Step "安装完成: $targetFile"
Write-Step "文件大小: $([math]::Round($file.Length / 1024, 1)) KB，时间: $($file.LastWriteTime)"
Write-Step ''
Write-Step '下一步：'
Write-Step '  1. 启动 After Effects（如果已打开请先完全退出再启动）。'
Write-Step '  2. 新建合成 -> 新建纯色层 -> 效果菜单里找 "RainDoll" 分类。'
Write-Step '  3. 详细验证步骤见 docs/BUILD.md 第 4 节。'
Read-Host '按回车键关闭'
