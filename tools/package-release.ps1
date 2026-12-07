# RainDoll 一键发布打包脚本（Windows x64）
# 产物：build\release\RainDoll-v0.3.0-win64.zip（含图形化安装程序 RainDollSetup.exe、RainDoll.aex 与使用说明）

$ErrorActionPreference = 'Stop'
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$repoRoot = Split-Path -Parent $PSScriptRoot
$version = '0.3.0'
$binDir = Join-Path $repoRoot 'build\bin'
$setupExe = Join-Path $binDir 'RainDollSetup.exe'
$aexFile = Join-Path $binDir 'RainDoll.aex'

if (-not (Test-Path -LiteralPath $setupExe) -or -not (Test-Path -LiteralPath $aexFile)) {
    throw '未找到编译产物 RainDollSetup.exe 或 RainDoll.aex，请先执行 Release 编译。'
}

$releaseRoot = Join-Path $repoRoot 'build\release'
$pkgName = "RainDoll-v$version-win64"
$pkgDir = Join-Path $releaseRoot $pkgName
$zipPath = Join-Path $releaseRoot "$pkgName.zip"

if (Test-Path -LiteralPath $pkgDir) {
    Remove-Item -LiteralPath $pkgDir -Recurse -Force
}
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}
New-Item -ItemType Directory -Path $pkgDir -Force | Out-Null

Copy-Item -LiteralPath $setupExe -Destination (Join-Path $pkgDir 'RainDollSetup.exe') -Force
Copy-Item -LiteralPath $aexFile -Destination (Join-Path $pkgDir 'RainDoll.aex') -Force
$manualFile = Join-Path $repoRoot 'docs\USER_MANUAL.md'
if (Test-Path -LiteralPath $manualFile) { Copy-Item -LiteralPath $manualFile -Destination (Join-Path $pkgDir 'RainDoll 使用手册.md') -Force }

$readme = @"
RainDoll v$version for Adobe After Effects (Windows x64)
======================================================

一、一键安装（推荐）
1. 请先完全关闭 Adobe After Effects。
2. 双击运行 RainDollSetup.exe。
3. 保持默认的「Adobe 公共 MediaCore（推荐，所有 AE 版本通用）」，点击「一键安装 / 更新」。
4. 在弹出的 Windows 管理员授权窗口点击「是」。
5. 重新打开 After Effects：新建合成 → 新建纯色层 → 在效果菜单找到「效果 → RainDoll → RainDoll」。

二、手动安装（备用）
将 RainDoll.aex 复制到：
  C:\Program Files\Adobe\Common\Plug-ins\7.0\MediaCore\RainDoll\RainDoll.aex
（或具体 AE 版本的 Support Files\Plug-ins\RainDoll\RainDoll.aex）

三、卸载方式
- 重新双击 RainDollSetup.exe 点击「卸载 RainDoll」；
- 或在 Windows「设置 → 应用 → 已安装的应用」中找到「RainDoll for After Effects」卸载。

四、报错与反馈
若遇到异常，弹窗会自动收集诊断信息并保存文档紧急备份，直接点击「发送报告」或「导出诊断包 (.zip)」发给开发者即可。
"@
[System.IO.File]::WriteAllText((Join-Path $pkgDir '使用说明.txt'), $readme, [System.Text.UTF8Encoding]::new($true))

Compress-Archive -Path "$pkgDir\*" -DestinationPath $zipPath -Force
$zipInfo = Get-Item -LiteralPath $zipPath
Write-Host "[RainDoll 打包] 完成: $zipPath ($([math]::Round($zipInfo.Length / 1MB, 2)) MB)"